// DXGI Present 钩子引擎实现：钩住 factory 导出与 swap chain vtable，捕获游戏交换链并在 Present 时渲染叠加层
// DXGI Present hook engine: hooks factory exports and swap-chain vtables, captures the game swap chain, and renders the overlay during Present
#include "cmm_dxgi_present_hook.h"
#include "cmm_function_hooks.h"
#include "cmm_method_hook_pool.h"
#include "../../core/cmm_log.h"
#include "../../core/cmm_com_release.h"

#include <MinHook.h>
#include <wrl/client.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>

namespace cmm::hook {
namespace {

// 将函数指针按位转换为 void*，用作 MinHook 的目标或替换地址
// Bit-cast a function pointer to void* for use as a MinHook target/replacement address
template <typename Fn>
void* FunctionToPointer(Fn fn) noexcept {
    void* ptr = nullptr;
    static_assert(sizeof(ptr) == sizeof(fn));
    std::memcpy(&ptr, &fn, sizeof(ptr));
    return ptr;
}

// 读取 COM 对象 vtable 的第 index 槽；读取前校验内存可读，防止崩溃
// Read slot `index` of a COM object's vtable, validating memory readability first to avoid crashing
void* ReadVtableSlot(void* instance, std::size_t index) {
    if (!instance || !IsReadableImageMemory(instance, sizeof(void*)))
        return nullptr;
    void** vtable = *reinterpret_cast<void***>(instance);
    if (!vtable || !IsReadableImageMemory(vtable + index, sizeof(void*)))
        return nullptr;
    return vtable[index];
}

// Streamline 公开原生接口解包（对齐 CrimsonRoute TryUnwrapStreamlineNativeInterface）
// Unwrap Streamline-wrapped interfaces to their native counterparts (aligned with CrimsonRoute TryUnwrapStreamlineNativeInterface)
using SlGetNativeInterfaceFn = std::int32_t (*)(void*, void**);

// 通过 sl.interposer.dll 导出的 slGetNativeInterface 取得未包装的原生接口
// Obtain the unwrapped native interface via slGetNativeInterface exported by sl.interposer.dll
template <typename Interface>
Interface* TryUnwrapStreamlineNativeInterface(Interface* incoming) {
    if (!incoming) return nullptr;
    const HMODULE streamline = GetModuleHandleW(L"sl.interposer.dll");
    if (!streamline) return nullptr;
    const FARPROC exported = GetProcAddress(streamline, "slGetNativeInterface");
    if (!exported) return nullptr;
    SlGetNativeInterfaceFn getNative = nullptr;
    static_assert(sizeof(getNative) == sizeof(exported));
    std::memcpy(&getNative, &exported, sizeof(getNative));
    void* native = nullptr;
    if (getNative(incoming, &native) != 0 || !native) return nullptr;
    return static_cast<Interface*>(native);
}

// ===== 捕获的 D3D12 DIRECT Queue（含 ResizeBuffers1 逐缓冲队列支持） =====
// ===== Captured D3D12 DIRECT queues (with per-back-buffer queues supplied by ResizeBuffers1) =====
// 捕获表与逐缓冲队列数组的容量上限
// Capacity limits for the capture table and the per-back-buffer queue array
constexpr std::size_t kMaxCapturedQueues = 8;
constexpr std::size_t kMaxPresentQueues = 8;

// 单条交换链的捕获记录：app/native/hook 三个身份、输出窗口与 D3D12 命令队列（创建期队列或逐缓冲队列）
// Capture record for one swap chain: app/native/hook identities, output window, and the D3D12 command queue(s)
struct CapturedD3D12Queue {
    IDXGISwapChain* appSwapChain = nullptr;
    IDXGISwapChain* nativeSwapChain = nullptr;
    IDXGISwapChain* hookSwapChain = nullptr;
    std::uintptr_t appSwapChainIdentity = 0;
    std::uintptr_t nativeSwapChainIdentity = 0;
    std::uintptr_t hookSwapChainIdentity = 0;
    HWND outputWindow = nullptr;
    ID3D12CommandQueue* commandQueue = nullptr;
    bool presentQueueOverrideObserved = false;
    UINT presentQueueCount = 0;
    std::array<ID3D12CommandQueue*, kMaxPresentQueues> presentQueues{};
};

// 释放并清空逐缓冲 present 队列数组
// Release and clear the per-back-buffer present queue array
void ReleaseCapturedPresentQueues(CapturedD3D12Queue* captured) {
    if (!captured) return;
    for (auto*& queue : captured->presentQueues) SafeRelease(&queue);
    captured->presentQueueCount = 0;
}

// 用规范化 COM 身份令牌判断 incoming 是否匹配捕获记录中的任一交换链
// Check via the canonical COM identity token whether `incoming` matches any swap chain in the record
bool CapturedSwapChainMatches(const CapturedD3D12Queue& captured,
                              IUnknown* incoming) {
    if (!incoming) return false;
    const std::uintptr_t identity = CanonicalComIdentityToken(incoming);
    return identity != 0 &&
        (captured.appSwapChainIdentity == identity ||
         captured.nativeSwapChainIdentity == identity ||
         captured.hookSwapChainIdentity == identity);
}

// 保护捕获表的互斥锁、环形槽位数组与下一个写入槽位下标
// Mutex guarding the capture table, the ring-buffer slot array, and the next write slot index
std::mutex g_capturedD3D12QueueMutex;
std::array<CapturedD3D12Queue, kMaxCapturedQueues> g_capturedD3D12Queues{};
std::size_t g_nextCapturedD3D12QueueSlot = 0;

// 为交换链挑选 present 队列：观察到逐缓冲覆盖时按当前后缓冲索引取队列，否则回退到创建期队列；返回前 AddRef
// Pick the present queue: use the per-back-buffer queue at the current back-buffer index when observed, else fall back to the creation-time queue; AddRef before returning
ID3D12CommandQueue* AcquireCapturedQueueForSwapChain(
    const CapturedD3D12Queue& captured, IDXGISwapChain* swapChain) {
    if (!swapChain) return nullptr;
    ID3D12CommandQueue* queue = nullptr;
    if (captured.presentQueueOverrideObserved) {
        IDXGISwapChain3* swapChain3 = nullptr;
        if (FAILED(swapChain->QueryInterface(
                __uuidof(IDXGISwapChain3),
                reinterpret_cast<void**>(&swapChain3))) ||
            !swapChain3) {
            return nullptr;
        }
        const UINT index = swapChain3->GetCurrentBackBufferIndex();
        swapChain3->Release();
        if (index >= captured.presentQueueCount ||
            index >= captured.presentQueues.size()) {
            return nullptr;
        }
        queue = captured.presentQueues[index];
    } else {
        queue = captured.commandQueue;
    }
    if (!queue || !QueueMatchesSwapChainDevice(swapChain, queue))
        return nullptr;
    queue->AddRef();
    return queue;
}

// 先按交换链身份查找捕获的 present 队列；身份不可用时按输出窗口做“唯一命中”回退
// Find the captured present queue by swap-chain identity first; fall back to a unique output-window match when identity is unavailable
ID3D12CommandQueue* FindCapturedPresentQueue(IDXGISwapChain* swapChain) {
    if (!swapChain) return nullptr;
    const std::uintptr_t identity = CanonicalComIdentityToken(swapChain);
    if (identity == 0) return nullptr;
    std::unique_lock<std::mutex> lock(g_capturedD3D12QueueMutex,
                                      std::try_to_lock);
    if (!lock.owns_lock()) return nullptr;

// 第一遍：按身份令牌精确匹配
// Pass 1: exact match on the identity token
    for (const CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (captured.appSwapChainIdentity == identity ||
            captured.nativeSwapChainIdentity == identity ||
            captured.hookSwapChainIdentity == identity) {
            return AcquireCapturedQueueForSwapChain(captured, swapChain);
        }
    }
    const HWND window = GetSwapChainWindow(swapChain);
    ID3D12CommandQueue* uniqueFallback = nullptr;
// 第二遍：按窗口回退，要求唯一命中，多候选则放弃
// Pass 2: window-based fallback requiring a unique hit; ambiguous matches are rejected
    for (const CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (!window || captured.outputWindow != window) continue;
        ID3D12CommandQueue* candidate =
            AcquireCapturedQueueForSwapChain(captured, swapChain);
        if (!candidate) continue;
        if (uniqueFallback) {
            candidate->Release();
            uniqueFallback->Release();
            return nullptr;
        }
        uniqueFallback = candidate;
    }
    return uniqueFallback;
}

// 释放一条捕获记录持有的队列引用并清空该槽位
// Release the queue references held by one capture record and clear the slot
void ClearCapturedD3D12Queue(CapturedD3D12Queue* captured) {
    if (!captured) return;
    SafeRelease(&captured->commandQueue);
    ReleaseCapturedPresentQueues(captured);
    *captured = {};
}

// 为新捕获的交换链选槽位（调用方持锁）：同一 HWND 同时只能有一条 flip 交换链，因此同窗口的旧记录与窗口已销毁的记录一律淘汰并释放队列引用
// Pick the slot for a newly captured swap chain (caller holds the lock): an HWND carries only one flip swap chain at a time, so older records for the same window and records whose window is gone are evicted and their queue references released
CapturedD3D12Queue* ClaimCapturedD3D12QueueSlotLocked(
    std::uintptr_t appSwapChainIdentity, std::uintptr_t nativeSwapChainIdentity,
    std::uintptr_t hookSwapChainIdentity, HWND outputWindow) {
// 优先复用身份匹配的旧槽位，其次找空槽，最后环形覆盖
// Prefer the identity-matching slot, then an empty slot, finally ring overwrite
    CapturedD3D12Queue* destination = nullptr;
    for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if ((appSwapChainIdentity != 0 &&
             captured.appSwapChainIdentity == appSwapChainIdentity) ||
            (nativeSwapChainIdentity != 0 &&
             captured.nativeSwapChainIdentity == nativeSwapChainIdentity) ||
            (hookSwapChainIdentity != 0 &&
             captured.hookSwapChainIdentity == hookSwapChainIdentity)) {
            destination = &captured;
            break;
        }
    }
    for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (&captured == destination || !captured.outputWindow) continue;
        if (captured.outputWindow == outputWindow ||
            !IsWindow(captured.outputWindow)) {
            ClearCapturedD3D12Queue(&captured);
        }
    }
    if (!destination) {
        for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
            if (!captured.appSwapChain && !captured.nativeSwapChain &&
                !captured.hookSwapChain) {
                destination = &captured;
                break;
            }
        }
    }
    if (!destination) {
        destination = &g_capturedD3D12Queues[
            g_nextCapturedD3D12QueueSlot++ % g_capturedD3D12Queues.size()];
    }
    return destination;
}

// 写入 resize 后的逐缓冲队列（调用方持锁）：空集或无效集视为“无覆盖”，回退到创建期队列，而不是永远找不到队列
// Store the per-back-buffer queues after a resize (caller holds the lock): an empty or invalid set means "no override" and falls back to the creation queue instead of finding no queue forever
void StoreResizePresentQueuesLocked(
    CapturedD3D12Queue* captured, bool valid, UINT bufferCount,
    std::array<ID3D12CommandQueue*, kMaxPresentQueues>& verified) {
    if (!captured) return;
    ReleaseCapturedPresentQueues(captured);
    valid = valid && bufferCount != 0 && bufferCount <= verified.size();
    captured->presentQueueOverrideObserved = valid;
    if (!valid) return;
    captured->presentQueueCount = bufferCount;
    for (UINT index = 0; index < bufferCount; ++index) {
        captured->presentQueues[index] = verified[index];
        verified[index] = nullptr;
    }
}

// 判断输出窗口是否属于某条已捕获的 D3D12 游戏交换链；拿不到锁时保守返回 false
// Whether a window is the output of a captured D3D12 game swap chain; conservatively false when the lock is busy
bool IsCapturedOutputWindow(HWND window) {
    if (!window) return false;
    std::unique_lock<std::mutex> lock(g_capturedD3D12QueueMutex,
                                      std::try_to_lock);
    if (!lock.owns_lock()) return false;
    for (const CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (captured.outputWindow == window) return true;
    }
    return false;
}

// 判断已锁定的叠加层窗口是否应让位给 candidate：未锁定时照旧接受；旧窗口已销毁时接受可见候选；旧窗口隐藏时只接受可见且已捕获的 D3D12 窗口；两个存活可见窗口之间从不切换，避免来回抖动
// Whether the latched overlay window should yield to `candidate`: accept as before when nothing is latched; when the old window is destroyed accept a visible candidate; when it is hidden accept only a visible captured D3D12 window; never switch between two live visible windows, so it cannot flap
bool ShouldReplaceOverlayGameWindow(HWND latched, HWND candidate,
                                    bool candidateCaptured) {
    if (!candidate || candidate == latched || !IsWindow(candidate))
        return false;
    DWORD processId = 0;
    GetWindowThreadProcessId(candidate, &processId);
    if (processId != GetCurrentProcessId()) return false;
    if (!latched) return true;
    if (!IsWindow(latched)) return IsWindowVisible(candidate) != FALSE;
    if (IsWindowVisible(latched)) return false;
    return candidateCaptured && IsWindowVisible(candidate) != FALSE;
}

// ===== 非阻塞 Resize 状态机（对齐 CrimsonRoute PresentRendererResizeState） =====
// ===== Non-blocking resize state machine (aligned with CrimsonRoute PresentRendererResizeState) =====
// 渲染器在 resize 期间的处理状态
// Renderer handling state during a resize
enum class PresentRendererResizeState : std::uint8_t {
// 空闲：正常渲染
// Idle: normal rendering
    Idle = 0,
// 可重试的 resize 失败：释放 GPU 资源，等下一次 Present 重试
// Retryable resize failure: release GPU resources and retry on the next Present
    ReleaseForRetry,
// resize 成功：重新绑定后恢复渲染
// Resize succeeded: rebind, then resume rendering
    RebindAfterSuccess
};

// 判断 resize 的 HRESULT 是否为可重试失败（INVALID_CALL 或 WAS_STILL_DRAWING）
// Whether the resize HRESULT is a retryable failure (INVALID_CALL or WAS_STILL_DRAWING)
bool IsRetryableResizeFailure(HRESULT result) noexcept {
    return result == DXGI_ERROR_INVALID_CALL ||
        result == DXGI_ERROR_WAS_STILL_DRAWING;
}

// ===== 全局引擎状态 =====
// ===== Global engine state =====
// 叠加渲染后端实例
// Overlay render backend instance
PresentBackend& g_backend = *new PresentBackend;
std::mutex g_overlayRenderMutex;
std::mutex g_factoryHookMutex;
std::mutex g_gameSwapChainHookMutex;

// 注入的帧准备/渲染/请求关闭回调
// Injected frame-prepare, render, and request-close callbacks
HMODULE g_selfModule = nullptr;
PresentFramePrepareCallback g_prepareCb;
PresentRenderCallback g_renderCb;
PresentRequestCloseCallback g_closeCb;

// Present 钩子就绪标志、resize 计数与渲染器 resize 状态
// Present-hook ready flag, resize counter, and renderer resize state
std::atomic<int> g_presentHookReady{0};
std::atomic<int> g_resizeInProgress{0};
std::atomic<PresentRendererResizeState> g_presentRendererResizeState{
    PresentRendererResizeState::Idle};
std::atomic<HWND> g_overlayGameWindow{nullptr};
std::atomic<ULONGLONG> g_rendererRetryAfterTick{0};
std::atomic<bool> g_firstCaptureLogged{false};

// 最近一帧的呈现统计：帧序号单调递增，QPC 在原 Present 之前读取，帧间隔用于帧率显示
// Latest present statistics: the frame index increases monotonically, the QPC is read before the original Present and the interval feeds the frame-rate display
std::atomic<std::uint64_t> g_presentFrameIndex{0};
std::atomic<std::int64_t> g_presentQpc{0};
std::atomic<double> g_presentQpcFrequency{0.0};
std::atomic<float> g_presentFrameSeconds{0.0f};

// 各层钩子安装状态掩码（位含义见各安装处注释）
// Per-layer hook installation status masks (bit meanings documented at the install sites)
std::atomic<std::uint32_t> g_dxgiExportHookStatusMask{0};
std::atomic<std::uint32_t> g_streamlineDxgiExportHookStatusMask{0};
std::atomic<std::uint32_t> g_dxgiFactoryMethodHookStatusMask{0};
std::atomic<std::uint32_t> g_dxgiSwapChainHookStatusMask{0};
std::atomic<HRESULT> g_dxgiFactoryProbeResult{E_NOINTERFACE};
// 已尝试安装导出钩子的 sl.interposer.dll 模块句柄：同一模块失败后不再每 200ms 重试（避免反复创建探测 factory 与刷日志）
// sl.interposer.dll module handle whose export hooks were already attempted: after a failure the same module is not retried every 200 ms (no repeated probe factories and log lines)
std::atomic<HMODULE> g_streamlineExportHookAttemptModule{nullptr};

// 加载器回调只比较模块名并通过 ntdll 唤醒工作线程；实际安装在加载器锁外执行。
// The loader callback only compares the module name and wakes the worker through ntdll; installation runs outside the loader lock.
struct ModuleNotificationData {
    ULONG flags;
    const UNICODE_STRING* fullName;
    const UNICODE_STRING* baseName;
    void* base;
    ULONG size;
};
using RegisterNotificationFn = NTSTATUS(NTAPI*)(ULONG, void(NTAPI*)(ULONG, const ModuleNotificationData*, void*), void*, void**);
using UnregisterNotificationFn = NTSTATUS(NTAPI*)(void*);
using SignalEventFn = NTSTATUS(NTAPI*)(HANDLE, LONG*);
HANDLE g_moduleWake = nullptr;
void* g_moduleNotification = nullptr;
UnregisterNotificationFn g_unregisterNotification = nullptr;
SignalEventFn g_signalModuleEvent = nullptr;
HMODULE g_streamlineRetained = nullptr;
std::mutex g_bootstrapMutex;

void NTAPI OnModuleLoaded(ULONG reason, const ModuleNotificationData* data, void*) {
    if (reason != 1 || !data || !data->baseName || !data->baseName->Buffer) return;
    constexpr wchar_t expected[] = L"sl.interposer.dll";
    if (data->baseName->Length != sizeof(expected) - sizeof(wchar_t)) return;
    for (std::size_t i = 0; i < std::size(expected) - 1; ++i) {
        auto c = data->baseName->Buffer[i];
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if (c != expected[i]) return;
    }
    if (g_signalModuleEvent && g_moduleWake) g_signalModuleEvent(g_moduleWake, nullptr);
}

void StartModuleNotifications() {
    const auto ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto subscribe = reinterpret_cast<RegisterNotificationFn>(GetProcAddress(ntdll, "LdrRegisterDllNotification"));
    g_unregisterNotification = reinterpret_cast<UnregisterNotificationFn>(GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
    g_signalModuleEvent = reinterpret_cast<SignalEventFn>(GetProcAddress(ntdll, "NtSetEvent"));
    if (!subscribe || !g_unregisterNotification || !g_signalModuleEvent) return;
    g_moduleWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (g_moduleWake && subscribe(0, &OnModuleLoaded, nullptr, &g_moduleNotification) < 0) {
        CloseHandle(g_moduleWake);
        g_moduleWake = nullptr;
    }
}

void StopModuleNotifications() {
    if (g_moduleNotification) g_unregisterNotification(g_moduleNotification);
    g_moduleNotification = nullptr;
    if (g_moduleWake) CloseHandle(g_moduleWake);
    g_moduleWake = nullptr;
}

// SetColorSpace1 记录的颜色空间提示：目标交换链、颜色空间值与有效标志
// Color-space hint recorded from SetColorSpace1: target swap chain, color-space value, and validity flag
std::atomic<IDXGISwapChain*> g_presentColorSpaceHintSwapChain{nullptr};
std::atomic<int> g_presentColorSpaceHint{
    DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709};
std::atomic<int> g_presentColorSpaceHintValid{0};

// Present 钩子重入守卫（线程局部）/ Re-entry guard for the Present hooks (thread-local)
thread_local bool g_insideDxgiPresentHook = false;

// ===== 函数指针与 FunctionHook 槽（对齐 CrimsonRoute） =====
// ===== Function pointer typedefs and FunctionHook slots (aligned with CrimsonRoute) =====
// 各被钩 DXGI 入口的原始函数指针类型
// Original function pointer types for the hooked DXGI entry points
using CreateDxgiFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
using CreateDxgiFactory1Fn = HRESULT(WINAPI*)(REFIID, void**);
using CreateDxgiFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateSwapChainForHwndFn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using CreateSwapChainForCoreWindowFn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*,
    IDXGIOutput*, IDXGISwapChain1**);
using CreateSwapChainForCompositionFn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGIFactory2*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*,
    IDXGISwapChain1**);
using DxgiPresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using DxgiPresent1Fn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using DxgiResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using DxgiResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT, const UINT*,
    IUnknown* const*);
using DxgiSetColorSpaceFn = HRESULT(STDMETHODCALLTYPE*)(
    IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE);

// 各钩子的 FunctionHook 槽（MinHook 目标与原函数保存处）
// FunctionHook slots for each hook (MinHook targets and saved originals)
FunctionHook g_createDxgiFactoryExportHook{};
FunctionHook g_createDxgiFactory1ExportHook{};
FunctionHook g_createDxgiFactory2ExportHook{};
FunctionHook g_createStreamlineDxgiFactoryExportHook{};
FunctionHook g_createStreamlineDxgiFactory1ExportHook{};
FunctionHook g_createStreamlineDxgiFactory2ExportHook{};

// 原始函数指针保存处（由 MinHook 在安装时填写）
// Saved original function pointers (filled by MinHook at install time)
CreateDxgiFactoryFn g_originalCreateDxgiFactory = nullptr;
CreateDxgiFactory1Fn g_originalCreateDxgiFactory1 = nullptr;
CreateDxgiFactory2Fn g_originalCreateDxgiFactory2 = nullptr;
CreateDxgiFactoryFn g_originalCreateStreamlineDxgiFactory = nullptr;
CreateDxgiFactory1Fn g_originalCreateStreamlineDxgiFactory1 = nullptr;
CreateDxgiFactory2Fn g_originalCreateStreamlineDxgiFactory2 = nullptr;

// ===== Present 核心渲染与非阻塞状态维护 =====
// ===== Core Present rendering and non-blocking resize-state upkeep =====
// 在游戏 Present 之前渲染叠加层：按需绑定后端（D3D12 优先、D3D11 回退）并提交渲染
// Render the overlay before the game's Present: bind the backend on demand (D3D12 first, D3D11 fallback) and submit
 void RenderPresentOverlay(IDXGISwapChain* swapChain, UINT flags) {
    if (!swapChain || (flags & DXGI_PRESENT_TEST) != 0 ||
        g_presentHookReady.load(std::memory_order_acquire) == 0 ||
        !IsRuntimeHooksActive() ||
        g_resizeInProgress.load(std::memory_order_acquire) != 0) {
        return;
    }

    const HWND swapChainWindow = GetSwapChainWindow(swapChain);
    HWND latchedWindow = g_overlayGameWindow.load(std::memory_order_acquire);
    // 已锁定窗口被销毁或隐藏（启动画面、游戏重建窗口）时改锁到当前呈现的窗口
    // Re-latch to the presenting window when the latched one was destroyed or hidden (splash screen, window recreated by the game)
    if (swapChainWindow && swapChainWindow != latchedWindow &&
        (!latchedWindow || !IsWindow(latchedWindow) ||
         !IsWindowVisible(latchedWindow)) &&
        ShouldReplaceOverlayGameWindow(
            latchedWindow, swapChainWindow,
            IsCapturedOutputWindow(swapChainWindow)) &&
        g_overlayGameWindow.compare_exchange_strong(
            latchedWindow, swapChainWindow, std::memory_order_acq_rel) &&
        latchedWindow) {
        LogInfo("overlay_game_window_relatched=1; old=%p; new=%p; "
                "source=present",
                static_cast<void*>(latchedWindow),
                static_cast<void*>(swapChainWindow));
    }

    const HWND gameWindow = g_overlayGameWindow.load(std::memory_order_acquire);
    if (!gameWindow || swapChainWindow != gameWindow) return;

    std::unique_lock<std::mutex> lock(g_overlayRenderMutex, std::try_to_lock);
    if (!lock.owns_lock()) return;
    // 仅应用提交边界使用应用队列，跳过已识别代理的原生调度线程入口。
    // Use the application queue only at its submission boundary, skipping the native pacing entry of a known proxy.
    {
        std::lock_guard captureLock(g_capturedD3D12QueueMutex);
        const auto identity = CanonicalComIdentityToken(swapChain);
        for (const auto& capture : g_capturedD3D12Queues) {
            if (capture.nativeSwapChainIdentity == identity && capture.appSwapChainIdentity != identity) return;
        }
    }
    const bool shouldDraw = g_prepareCb ? g_prepareCb(gameWindow) : false;
    const PresentRendererResizeState resizeStateBeforeLock =
        g_presentRendererResizeState.load(std::memory_order_acquire);
    if (!shouldDraw &&
        resizeStateBeforeLock == PresentRendererResizeState::Idle) {
        return;
    }
    if (IsIconic(gameWindow)) return;

    // 持锁后再查一次：另一线程的 resize 可能在入口检查之后才开始
    // Re-check under the lock: a resize on another thread may have started after the entry check
    if (g_resizeInProgress.load(std::memory_order_acquire) != 0) return;

    const PresentRendererResizeState resizeState =
        g_presentRendererResizeState.load(std::memory_order_acquire);
// ReleaseForRetry / RebindAfterSuccess：无等待释放旧资源（GPU 未完成则下一帧再试），成功后转回 Idle 并按当前描述重新绑定。
// ReleaseForRetry / RebindAfterSuccess: release stale resources without waiting (retry next frame if the GPU is not done), then go back to Idle and rebind from the current desc.
// 后端不跨帧持有 backbuffer，重绑不会妨碍游戏重试 ResizeBuffers；游戏若从不重试，也不会永久停在 ReleaseForRetry。
// The backend holds no back buffer across frames, so rebinding cannot block a ResizeBuffers retry; if the game never retries, we no longer stay in ReleaseForRetry forever.
    if (resizeState != PresentRendererResizeState::Idle) {
        if (!g_backend.TryReleaseGpuResourcesWithoutWait()) return;
        PresentRendererResizeState expected = resizeState;
        if (!g_presentRendererResizeState.compare_exchange_strong(
                expected, PresentRendererResizeState::Idle,
                std::memory_order_acq_rel)) {
            return;
        }
    }
    if (!shouldDraw) return;

    const ULONGLONG now = GetTickCount64();
    if (now < g_rendererRetryAfterTick.load(std::memory_order_relaxed)) return;

    ID3D12CommandQueue* frameQueue = FindCapturedPresentQueue(swapChain);

    if (!g_backend.IsBound() || g_backend.GetBoundSwapChain() != swapChain) {
        const bool hintValid =
            g_presentColorSpaceHintValid.load(std::memory_order_acquire) != 0 &&
            g_presentColorSpaceHintSwapChain.load(std::memory_order_acquire) ==
                swapChain;
        const auto hintCs = static_cast<DXGI_COLOR_SPACE_TYPE>(
            g_presentColorSpaceHint.load(std::memory_order_acquire));

        bool bound = false;
        if (frameQueue) {
            frameQueue->AddRef();
            bound = g_backend.BindD3D12(swapChain, frameQueue, hintCs,
                                        hintValid);
        }
        if (!bound) {
            bound = g_backend.BindD3D11(swapChain, hintCs, hintValid);
        }
// 两种后端都绑定失败：冷却 1000ms 后再试，避免逐帧重试
// Both backends failed to bind: cool down for 1000ms before retrying to avoid per-frame retries
        if (!bound) {
            SafeRelease(&frameQueue);
            g_rendererRetryAfterTick.store(now + 1000,
                                           std::memory_order_relaxed);
            return;
        }
    }

    const auto res = g_backend.RenderAndSubmit(swapChain, frameQueue,
                                               g_selfModule, g_renderCb);
    SafeRelease(&frameQueue);

    if (res.swapChainChanged) {
// 交换链描述已变（未被钩住的 resize 等）：下一帧释放并重新绑定
// The swap-chain desc changed (e.g. an untracked resize): release and rebind on the next frame
        PresentRendererResizeState expected = PresentRendererResizeState::Idle;
        g_presentRendererResizeState.compare_exchange_strong(
            expected, PresentRendererResizeState::RebindAfterSuccess,
            std::memory_order_acq_rel);
    } else if (!res.keepOpen && g_closeCb) {
        g_closeCb();
// 渲染目标被重建：冷却 250ms 后重试绑定
// Render target was recreated: cool down 250ms before rebinding
    } else if (res.recreateTarget) {
        g_rendererRetryAfterTick.store(now + 250, std::memory_order_relaxed);
    }
}

// RecordPresentFrame：记录本帧序号、Present 前的 QPC 值、时钟频率与帧间隔，供模组查询与诊断页显示
// RecordPresentFrame: record this frame's index, the QPC value read before Present, the clock frequency and the frame interval for mod queries and the diagnostics page
void RecordPresentFrame() {
    if (g_presentQpcFrequency.load(std::memory_order_relaxed) <= 0.0) {
        LARGE_INTEGER frequency{};
        if (QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0) {
            g_presentQpcFrequency.store(static_cast<double>(frequency.QuadPart), std::memory_order_release);
        }
    }
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    const std::int64_t previous = g_presentQpc.exchange(now.QuadPart, std::memory_order_acq_rel);
    const double qpcFrequency = g_presentQpcFrequency.load(std::memory_order_acquire);
    // 只有正数且不超过一秒的间隔才作为本帧时长，长时间挂起不写入误导性帧率
    // Only a positive interval of at most one second becomes this frame's duration so a long stall cannot report a misleading frame rate
    if (previous > 0 && qpcFrequency > 0.0) {
        const double seconds = static_cast<double>(now.QuadPart - previous) / qpcFrequency;
        g_presentFrameSeconds.store(seconds > 0.0 && seconds <= 1.0 ? static_cast<float>(seconds) : 0.0f,
                                    std::memory_order_release);
    }
    g_presentFrameIndex.fetch_add(1, std::memory_order_acq_rel);
}

// ===== SwapChain 钩子回调（对齐 CrimsonRoute） =====
// ===== SwapChain hook callbacks (aligned with CrimsonRoute) =====
// 两种 Present 入口共用渲染流程，保留每个钩子槽的原函数与异常安全重入复位。
// Share rendering between Present entries while retaining each hook slot's original function and exception-safe reentry reset.
template <typename Fn, typename SwapChain, typename... Extra>
HRESULT CallPresentWithOverlay(Fn original, SwapChain* swapChain, UINT syncInterval, UINT flags, Extra... extra) {
    if (g_insideDxgiPresentHook)
        return original ? original(swapChain, syncInterval, flags, extra...) : E_FAIL;
    g_insideDxgiPresentHook = true;
    struct ResetPresent { ~ResetPresent() { g_insideDxgiPresentHook = false; } } resetPresent;
    if ((flags & DXGI_PRESENT_TEST) == 0) {
        RecordPresentFrame();
        try { RenderPresentOverlay(swapChain, flags); } catch (...) {}
    }
    return original ? original(swapChain, syncInterval, flags, extra...) : E_FAIL;
}

// 各入口独立记录在途调用，原函数由对应池槽传入。
// Track in-flight calls at each entry, receiving the original function from its corresponding pool slot.
HRESULT STDMETHODCALLTYPE PresentHook(DxgiPresentFn original, IDXGISwapChain* swapChain,
                                      UINT syncInterval, UINT flags) {
    ScopedRuntimeHookCall hookCall;
    return CallPresentWithOverlay(original, swapChain, syncInterval, flags);
}

HRESULT STDMETHODCALLTYPE Present1Hook(DxgiPresent1Fn original, IDXGISwapChain1* swapChain,
                                       UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) {
    ScopedRuntimeHookCall hookCall;
    return CallPresentWithOverlay(original, swapChain, syncInterval, flags, parameters);
}

// IDXGISwapChain3::SetColorSpace1 钩子：记录成功请求，颜色状态实际改变时才为已绑定链安排重绑。
// IDXGISwapChain3::SetColorSpace1 hook: record successful requests and rebind the bound chain only when its color state changes.
HRESULT STDMETHODCALLTYPE SetColorSpace1Hook(DxgiSetColorSpaceFn original,
    IDXGISwapChain3* swapChain, DXGI_COLOR_SPACE_TYPE colorSpace) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = original ? original(swapChain, colorSpace) : E_FAIL;
    if (swapChain && SUCCEEDED(result)) {
        std::lock_guard renderLock(g_overlayRenderMutex);
        if (GetSwapChainWindow(swapChain) != g_overlayGameWindow.load(std::memory_order_acquire)) return result;
        const bool supported = IsSupportedPresentColorSpace(colorSpace);
        const bool sameChain = g_presentColorSpaceHintSwapChain.load(std::memory_order_acquire) == swapChain;
        const bool wasSupported = g_presentColorSpaceHintValid.load(std::memory_order_acquire) != 0;
        const bool hintChanged = !sameChain || wasSupported != supported ||
            (supported && g_presentColorSpaceHint.load(std::memory_order_acquire) != static_cast<int>(colorSpace));
        // 首次颜色通知也可能等于绑定时从缓冲格式推断的实际状态。
        // The first color notification may also match the effective state inferred from the buffer format at bind time.
        const bool changed = supported ? !g_backend.MatchesBoundColorSpace(swapChain, colorSpace) : hintChanged;
        // 切回前台时可能重复设置原有颜色空间；同值通知保留纹理、字体和命令槽，避免空帧。
        // Returning to the foreground may repeat the current color space; keep textures, fonts and command slots on identical notifications to avoid blank frames.
        // 失败请求不会改变 DXGI 状态，也不应覆盖之前已接受的提示。
        // Failed requests do not change DXGI state and must not overwrite the previously accepted hint.
        g_presentColorSpaceHintSwapChain.store(swapChain, std::memory_order_release);
        g_presentColorSpaceHint.store(static_cast<int>(colorSpace), std::memory_order_release);
        g_presentColorSpaceHintValid.store(supported ? 1 : 0, std::memory_order_release);
        if (changed && SameCanonicalComIdentity(g_backend.GetBoundSwapChain(), swapChain)) {
            g_presentRendererResizeState.store(
                PresentRendererResizeState::RebindAfterSuccess,
                std::memory_order_release);
        }
    }
    return result;
}

// resize 开始：仅跟踪游戏窗口的交换链，递增 resize 计数并进入 ReleaseForRetry
// Resize start: track only the game window's swap chain, bump the resize counter and enter ReleaseForRetry
bool BeginPresentResize(IDXGISwapChain* swapChain) {
    if (!swapChain ||
        g_presentHookReady.load(std::memory_order_acquire) == 0 ||
        !IsRuntimeHooksActive() ||
        GetSwapChainWindow(swapChain) !=
            g_overlayGameWindow.load(std::memory_order_acquire)) {
        return false;
    }
    g_resizeInProgress.fetch_add(1, std::memory_order_acq_rel);
    g_presentRendererResizeState.store(
        PresentRendererResizeState::ReleaseForRetry, std::memory_order_release);
    return true;
}

// resize 结束：若已跟踪则递减 resize 计数
// Resize end: decrement the resize counter if it was tracked
void FinishPresentResize(bool tracked) {
    if (tracked) g_resizeInProgress.fetch_sub(1, std::memory_order_acq_rel);
}

// resize 前尝试无等待释放渲染器 GPU 资源；拿不到渲染锁则放弃，避免阻塞游戏线程
// Try releasing renderer GPU resources without waiting before a resize; give up if the render lock is held so the game thread never blocks
bool TryReleasePresentRendererBeforeResize(IDXGISwapChain* swapChain) {
    std::unique_lock<std::mutex> lock(g_overlayRenderMutex, std::try_to_lock);
    if (!lock.owns_lock()) return false;
    if (!g_backend.GetBoundSwapChain() ||
        g_backend.GetBoundSwapChain() != swapChain) {
        return true;
    }
    return g_backend.TryReleaseGpuResourcesWithoutWait();
}

// ResizeBuffers1 成功后捕获逐缓冲 present 队列：逐个 QI 为 ID3D12CommandQueue、解包 Streamline、校验 DIRECT 类型与设备匹配
// After ResizeBuffers1 succeeds, capture the per-back-buffer present queues: QI each to ID3D12CommandQueue, unwrap Streamline, verify DIRECT type and device match
void CaptureResizePresentQueues(IDXGISwapChain3* swapChain, UINT bufferCount,
                                IUnknown* const* presentQueues) {
    if (!swapChain || !presentQueues || bufferCount == 0) return;
    std::array<ID3D12CommandQueue*, kMaxPresentQueues> verified{};
    bool valid = bufferCount <= verified.size();
    // 逐个校验 present 队列，任一失败则整组作废
    // Validate each present queue; any failure invalidates the whole set
    for (UINT index = 0; valid && index < bufferCount; ++index) {
        ID3D12CommandQueue* queue = nullptr;
        if (!presentQueues[index] ||
            FAILED(presentQueues[index]->QueryInterface(
                __uuidof(ID3D12CommandQueue),
                reinterpret_cast<void**>(&queue))) ||
            !queue) {
            valid = false;
            break;
        }
        if (ID3D12CommandQueue* nativeAlias =
                TryUnwrapStreamlineNativeInterface(queue)) {
            queue->Release();
            queue = nativeAlias;
        }
        if (queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT ||
            !QueueMatchesSwapChainDevice(swapChain, queue)) {
            queue->Release();
            valid = false;
            break;
        }
        verified[index] = queue;
    }
    if (!valid) {
        for (auto*& queue : verified) SafeRelease(&queue);
    }

    bool matched = false;
    {
        std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
        for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
            if (!CapturedSwapChainMatches(captured, swapChain)) continue;
            matched = true;
            StoreResizePresentQueuesLocked(&captured, valid, bufferCount,
                                           verified);
            break;
        }
    }
    for (auto*& queue : verified) SafeRelease(&queue);
    if (matched) {
        LogInfo("resize_buffers1_present_queues=%s; requested_count=%u; "
                "captured_count=%u; fallback_to_creation_queue=%d",
                valid ? "updated" : "unusable", bufferCount,
                valid ? bufferCount : 0u, valid ? 0 : 1);
    }
}

// 普通 ResizeBuffers 成功后，D3D12 交换链回到创建期队列：清除 ResizeBuffers1 留下的逐缓冲覆盖
// After a successful plain ResizeBuffers a D3D12 swap chain is back on its creation queue: drop the per-back-buffer override left by ResizeBuffers1
void ResetResizePresentQueues(IDXGISwapChain* swapChain) {
    if (!swapChain) return;
    std::array<ID3D12CommandQueue*, kMaxPresentQueues> none{};
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (!CapturedSwapChainMatches(captured, swapChain)) continue;
        if (captured.presentQueueOverrideObserved)
            StoreResizePresentQueuesLocked(&captured, false, 0, none);
        break;
    }
}

// IDXGISwapChain::ResizeBuffers 钩子：调用前后维护非阻塞 resize 状态机
// IDXGISwapChain::ResizeBuffers hook: maintain the non-blocking resize state machine around the original call
// 两种 Resize 入口共用结果状态处理，作用域守卫仍负责释放在途计数。
// Share result-state handling between Resize entries while scope guards still release in-flight counts.
void StorePresentResizeResult(bool tracked, HRESULT result) {
    if (tracked) {
        g_presentRendererResizeState.store(
            SUCCEEDED(result)
                ? PresentRendererResizeState::RebindAfterSuccess
                : (IsRetryableResizeFailure(result)
                       ? PresentRendererResizeState::ReleaseForRetry
                       : PresentRendererResizeState::Idle),
            std::memory_order_release);
    }
}

HRESULT STDMETHODCALLTYPE ResizeBuffersHook(DxgiResizeBuffersFn original, IDXGISwapChain* swapChain,
                                            UINT bufferCount, UINT width,
                                            UINT height, DXGI_FORMAT format,
                                            UINT flags) {
    ScopedRuntimeHookCall hookCall;
    const bool tracked = BeginPresentResize(swapChain);
    struct EndResize { bool tracked; ~EndResize() { FinishPresentResize(tracked); } } endResize{tracked};
    if (tracked) (void)TryReleasePresentRendererBeforeResize(swapChain);
    const HRESULT result =
        original ? original(swapChain, bufferCount, width, height, format, flags)
                 : E_FAIL;
    if (SUCCEEDED(result)) ResetResizePresentQueues(swapChain);
    StorePresentResizeResult(tracked, result);
    return result;
}

// IDXGISwapChain3::ResizeBuffers1 钩子：成功时额外捕获逐缓冲 present 队列
// IDXGISwapChain3::ResizeBuffers1 hook: on success also capture the per-back-buffer present queues
HRESULT STDMETHODCALLTYPE ResizeBuffers1Hook(DxgiResizeBuffers1Fn original,
    IDXGISwapChain3* swapChain, UINT bufferCount, UINT width, UINT height,
    DXGI_FORMAT format, UINT flags, const UINT* nodeMasks,
    IUnknown* const* presentQueues) {
    ScopedRuntimeHookCall hookCall;
    const bool tracked = BeginPresentResize(swapChain);
    struct EndResize { bool tracked; ~EndResize() { FinishPresentResize(tracked); } } endResize{tracked};
    if (tracked) (void)TryReleasePresentRendererBeforeResize(swapChain);
    const HRESULT result = original
        ? original(swapChain, bufferCount, width, height, format, flags,
                   nodeMasks, presentQueues)
        : E_FAIL;
    if (SUCCEEDED(result) && presentQueues && bufferCount != 0) {
        CaptureResizePresentQueues(swapChain, bufferCount, presentQueues);
    }
    StorePresentResizeResult(tracked, result);
    return result;
}

// ===== SwapChain vtable 钩子安装（原子批量安装与一致性校验，对齐 CrimsonRoute） =====
// ===== SwapChain vtable hook installation (atomic batch install with consistency checks, aligned with CrimsonRoute) =====
// 在真实交换链的 vtable 上批量安装 Present/ResizeBuffers 等钩子；目标被其他模块占用时放弃，避免钩子冲突
// Batch-install Present/ResizeBuffers/etc. hooks on the real swap chain's vtable; bail out if a target is owned by another module to avoid hook conflicts
using PresentHooks = MethodHookPool<DxgiPresentFn, &PresentHook>;
using Present1Hooks = MethodHookPool<DxgiPresent1Fn, &Present1Hook>;
using ResizeHooks = MethodHookPool<DxgiResizeBuffersFn, &ResizeBuffersHook>;
using Resize1Hooks = MethodHookPool<DxgiResizeBuffers1Fn, &ResizeBuffers1Hook>;
using ColorHooks = MethodHookPool<DxgiSetColorSpaceFn, &SetColorSpace1Hook>;

bool InstallRealSwapChainHooks(IDXGISwapChain* swapChain) {
    if (!swapChain || !IsRuntimeHooksActive()) return false;
    std::lock_guard lock(g_gameSwapChainHookMutex);
    Microsoft::WRL::ComPtr<IDXGISwapChain1> chain1;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    swapChain->QueryInterface(IID_PPV_ARGS(&chain1));
    swapChain->QueryInterface(IID_PPV_ARGS(&chain3));
    const bool present = PresentHooks::Install(ReadVtableSlot(swapChain, 8));
    const bool resize = ResizeHooks::Install(ReadVtableSlot(swapChain, 13));
    const bool present1 = !chain1 || Present1Hooks::Install(ReadVtableSlot(chain1.Get(), 22));
    const bool resize1 = !chain3 || Resize1Hooks::Install(ReadVtableSlot(chain3.Get(), 39));
    const bool color = !chain3 || ColorHooks::Install(ReadVtableSlot(chain3.Get(), 38));
    if (present && resize && present1 && resize1 && color) {
        g_dxgiSwapChainHookStatusMask.fetch_or(0x05u | (chain1 ? 0x02u : 0u) | (chain3 ? 0x18u : 0u));
        g_presentHookReady.store(1, std::memory_order_release);
        return true;
    }
    return false;
}

// ===== SwapChain 捕获（严格按 CrimsonRoute 校验 D3D12 DIRECT 队列，防辅助 D3D11 链抢占） =====
// ===== Swap-chain capture (strictly requires a D3D12 DIRECT queue per CrimsonRoute so a helper D3D11 chain cannot hijack) =====
// factory 创建交换链后捕获：设备须能 QI 出与交换链匹配的 D3D12 DIRECT 队列，然后安装 vtable 钩子并写入捕获表
// After the factory creates a swap chain, capture it: the device must QI to a D3D12 DIRECT queue matching the swap chain, then install vtable hooks and register the capture table
bool CapturePresentSwapChain(IUnknown* device, IDXGISwapChain* swapChain,
                             HWND outputWindow) {
    if (!device || !swapChain || !IsRuntimeHooksActive()) return false;

    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(device->QueryInterface(
            __uuidof(ID3D12CommandQueue),
            reinterpret_cast<void**>(&queue))) ||
        !queue) {
        return false;
    }
    ID3D12CommandQueue* nativeQueue = TryUnwrapStreamlineNativeInterface(queue);
    const bool nativeQueueSelected = nativeQueue != nullptr;
    if (nativeQueue) {
        queue->Release();
        queue = nativeQueue;
    }
    if (queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) {
        queue->Release();
        return false;
    }

    IDXGISwapChain* nativeSwapChain =
        TryUnwrapStreamlineNativeInterface(swapChain);
    IDXGISwapChain* const hookSwapChain =
        swapChain;
    if (!QueueMatchesSwapChainDevice(hookSwapChain, queue)) {
        LogWarn("present_capture_device_mismatch=1; "
                "factory_swap_chain_hooked=0; queue_captured=0");
        queue->Release();
        SafeRelease(&nativeSwapChain);
        return false;
    }

    const std::uintptr_t appSwapChainIdentity =
        CanonicalComIdentityToken(swapChain);
    const std::uintptr_t nativeSwapChainIdentity =
        CanonicalComIdentityToken(nativeSwapChain);
    const bool hooksInstalled = InstallRealSwapChainHooks(hookSwapChain);
    const std::uintptr_t hookSwapChainIdentity =
        CanonicalComIdentityToken(hookSwapChain);
    if (!hooksInstalled) {
        queue->Release();
        SafeRelease(&nativeSwapChain);
        return false;
    }

    const HWND captureWindow =
        outputWindow ? outputWindow : GetSwapChainWindow(hookSwapChain);
    HWND relatchedFrom = nullptr;
    bool relatched = false;
    {
        std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
        CapturedD3D12Queue* destination = ClaimCapturedD3D12QueueSlotLocked(
            appSwapChainIdentity, nativeSwapChainIdentity,
            hookSwapChainIdentity, captureWindow);
        SafeRelease(&destination->commandQueue);
        ReleaseCapturedPresentQueues(destination);
        destination->presentQueueOverrideObserved = false;
        destination->appSwapChain = swapChain;
        destination->nativeSwapChain = nativeSwapChain;
        destination->hookSwapChain = hookSwapChain;
        destination->appSwapChainIdentity = appSwapChainIdentity;
        destination->nativeSwapChainIdentity = nativeSwapChainIdentity;
        destination->hookSwapChainIdentity = hookSwapChainIdentity;
        destination->outputWindow = captureWindow;
        destination->commandQueue = queue;
        // 首次锁定，或旧窗口已销毁/隐藏时改锁到新捕获的游戏窗口
        // Latch the first time, or re-latch to the newly captured game window when the old one was destroyed or hidden
        relatchedFrom = g_overlayGameWindow.load(std::memory_order_acquire);
        relatched =
            ShouldReplaceOverlayGameWindow(relatchedFrom, captureWindow, true) &&
            g_overlayGameWindow.compare_exchange_strong(
                relatchedFrom, captureWindow, std::memory_order_acq_rel);
        SafeRelease(&nativeSwapChain);
    }
    if (relatched && relatchedFrom) {
        LogInfo("overlay_game_window_relatched=1; old=%p; new=%p; "
                "source=capture",
                static_cast<void*>(relatchedFrom),
                static_cast<void*>(captureWindow));
    }

    if (!g_firstCaptureLogged.exchange(true, std::memory_order_acq_rel)) {
        LogInfo("present_boundary=factory_return_vtable_chain; "
                "native_swap_chain_available=%d; "
                "native_swap_chain_distinct=%d; hook_target=%s; "
                "queue_target=%s; hooks_installed=1",
                nativeSwapChainIdentity != 0 ? 1 : 0,
                nativeSwapChainIdentity != 0 &&
                        nativeSwapChainIdentity != appSwapChainIdentity
                    ? 1
                    : 0,
                hookSwapChain == swapChain ? "application" : "native",
                nativeQueueSelected ? "native" : "application");
    }
    return true;
}

// ===== Factory CreateSwapChain* 钩子 =====
// ===== Factory CreateSwapChain* hooks =====
// IDXGIFactory::CreateSwapChain 钩子：原始调用成功后捕获交换链
// IDXGIFactory::CreateSwapChain hook: capture the swap chain after the original call succeeds
HRESULT STDMETHODCALLTYPE CreateSwapChainHook(CreateSwapChainFn original,
    IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* description,
    IDXGISwapChain** swapChain) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = original
        ? original(factory, device, description, swapChain)
        : E_FAIL;
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        CapturePresentSwapChain(
            device, *swapChain,
            description ? description->OutputWindow : nullptr);
    }
    return result;
}

// IDXGIFactory2::CreateSwapChainForHwnd 钩子：成功后按目标窗口捕获
// IDXGIFactory2::CreateSwapChainForHwnd hook: capture with the target window on success
HRESULT STDMETHODCALLTYPE CreateSwapChainForHwndHook(CreateSwapChainForHwndFn original,
    IDXGIFactory2* factory, IUnknown* device, HWND window,
    const DXGI_SWAP_CHAIN_DESC1* description,
    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output,
    IDXGISwapChain1** swapChain) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = original
        ? original(factory, device, window, description,
                                           fullscreen, output, swapChain)
        : E_FAIL;
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        CapturePresentSwapChain(device, *swapChain, window);
    }
    return result;
}

// IDXGIFactory2::CreateSwapChainForCoreWindow 钩子：成功后捕获
// IDXGIFactory2::CreateSwapChainForCoreWindow hook: capture on success
HRESULT STDMETHODCALLTYPE CreateSwapChainForCoreWindowHook(CreateSwapChainForCoreWindowFn original,
    IDXGIFactory2* factory, IUnknown* device, IUnknown* window,
    const DXGI_SWAP_CHAIN_DESC1* description, IDXGIOutput* output,
    IDXGISwapChain1** swapChain) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = original
        ? original(factory, device, window,
                                                 description, output, swapChain)
        : E_FAIL;
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        CapturePresentSwapChain(device, *swapChain, nullptr);
    }
    return result;
}

// IDXGIFactory2::CreateSwapChainForComposition 钩子：成功后捕获
// IDXGIFactory2::CreateSwapChainForComposition hook: capture on success
HRESULT STDMETHODCALLTYPE CreateSwapChainForCompositionHook(CreateSwapChainForCompositionFn original,
    IDXGIFactory2* factory, IUnknown* device,
    const DXGI_SWAP_CHAIN_DESC1* description, IDXGIOutput* output,
    IDXGISwapChain1** swapChain) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = original
        ? original(factory, device, description,
                                                  output, swapChain)
        : E_FAIL;
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        CapturePresentSwapChain(device, *swapChain, nullptr);
    }
    return result;
}

// factory 创建返回后，按 vtable 槽位安装四个 CreateSwapChain* 钩子（跳过已匹配或被他模块占用的目标）
// After a factory is created, install the four CreateSwapChain* vtable hooks (skipping already-matching or foreign-owned targets)
using FactoryHooks = MethodHookPool<CreateSwapChainFn, &CreateSwapChainHook>;
using HwndFactoryHooks = MethodHookPool<CreateSwapChainForHwndFn, &CreateSwapChainForHwndHook>;
using CoreFactoryHooks = MethodHookPool<CreateSwapChainForCoreWindowFn, &CreateSwapChainForCoreWindowHook>;
using CompositionFactoryHooks = MethodHookPool<CreateSwapChainForCompositionFn, &CreateSwapChainForCompositionHook>;

bool InstallReturnedFactoryHooks(IUnknown* createdFactory) {
    if (!createdFactory || !IsRuntimeHooksActive()) return false;
    std::lock_guard installLock(g_factoryHookMutex);
    IDXGIFactory* factory = nullptr;
    IDXGIFactory2* factory2 = nullptr;
    createdFactory->QueryInterface(IID_PPV_ARGS(&factory));
    createdFactory->QueryInterface(IID_PPV_ARGS(&factory2));
    const bool legacyInstalled = FactoryHooks::Install(ReadVtableSlot(factory, 10));
    const bool hwndInstalled = HwndFactoryHooks::Install(ReadVtableSlot(factory2, 15));
    const bool coreWindowInstalled = CoreFactoryHooks::Install(ReadVtableSlot(factory2, 16));
    const bool compositionInstalled = CompositionFactoryHooks::Install(ReadVtableSlot(factory2, 24));

// factory 方法掩码：bit0=CreateSwapChain, bit1=ForHwnd, bit2=ForCoreWindow, bit3=ForComposition
// factory method mask: bit0=CreateSwapChain, bit1=ForHwnd, bit2=ForCoreWindow, bit3=ForComposition
    std::uint32_t mask =
        g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire);
    if (legacyInstalled) mask |= 0x01u;
    if (hwndInstalled) mask |= 0x02u;
    if (coreWindowInstalled) mask |= 0x04u;
    if (compositionInstalled) mask |= 0x08u;
    g_dxgiFactoryMethodHookStatusMask.store(mask, std::memory_order_release);

    SafeRelease(&factory2);
    SafeRelease(&factory);
    return legacyInstalled || hwndInstalled || coreWindowInstalled ||
        compositionInstalled;
}

// ===== DXGI / Streamline Factory 导出钩子 =====
// ===== DXGI / Streamline factory export hooks =====
// 原生 DXGI 和 Streamline 导出共用转发流程；两条路径都安装返回工厂的池化钩子。
// Native DXGI and Streamline exports share forwarding; both paths install pooled hooks on returned factories.
void InstallFactoryHooksAfterExport(HRESULT result, void** factory) {
    if (SUCCEEDED(result) && factory && *factory)
        InstallReturnedFactoryHooks(reinterpret_cast<IUnknown*>(*factory));
}

template <CreateDxgiFactoryFn& Original>
HRESULT WINAPI CreateDxgiFactoryExportHook(REFIID iid, void** factory) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = Original ? Original(iid, factory) : E_FAIL;
    InstallFactoryHooksAfterExport(result, factory);
    return result;
}

template <CreateDxgiFactory2Fn& Original>
HRESULT WINAPI CreateDxgiFactory2ExportHook(UINT flags, REFIID iid, void** factory) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = Original ? Original(flags, iid, factory) : E_FAIL;
    InstallFactoryHooksAfterExport(result, factory);
    return result;
}

// 安装 dxgi.dll（及已加载的 sl.interposer.dll）的 CreateDXGIFactory* 导出钩子，并做同提供者 factory 探测安装
// Install CreateDXGIFactory* export hooks on dxgi.dll (and sl.interposer.dll if loaded), then run the same-provider factory probe and install its method hooks
bool InstallDxgiFactoryExportHooks() {
    std::lock_guard bootstrapLock(g_bootstrapMutex);
    if (!IsRuntimeHooksActive()) return false;
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    if (!dxgi) dxgi = LoadLibraryW(L"dxgi.dll");
    if (!dxgi) return false;

    const FARPROC create0 = GetProcAddress(dxgi, "CreateDXGIFactory");
    const FARPROC create1 = GetProcAddress(dxgi, "CreateDXGIFactory1");
    const FARPROC create2 = GetProcAddress(dxgi, "CreateDXGIFactory2");

// 导出函数安装：已安装则跳过，否则经 MinHook 安装并保存原函数指针
// Export install: skip if already installed, otherwise install via MinHook and save the original pointer
    const auto install = [](FunctionHook* hook, FARPROC target,
                            void* replacement, PVOID* original) {
        if (!target) return false;
        if (IsFunctionHookInstalled(hook)) return true;
        return InstallFunctionHooks(
            {{hook, reinterpret_cast<void*>(target), replacement, original}});
    };

    const bool create0Installed = install(
        &g_createDxgiFactoryExportHook, create0,
        FunctionToPointer(&CreateDxgiFactoryExportHook<g_originalCreateDxgiFactory>),
        reinterpret_cast<PVOID*>(&g_originalCreateDxgiFactory));
    const bool create1Installed = install(
        &g_createDxgiFactory1ExportHook, create1,
        FunctionToPointer(&CreateDxgiFactoryExportHook<g_originalCreateDxgiFactory1>),
        reinterpret_cast<PVOID*>(&g_originalCreateDxgiFactory1));
    const bool create2Installed = install(
        &g_createDxgiFactory2ExportHook, create2,
        FunctionToPointer(&CreateDxgiFactory2ExportHook<g_originalCreateDxgiFactory2>),
        reinterpret_cast<PVOID*>(&g_originalCreateDxgiFactory2));

// dxgi.dll 导出掩码：bit0=CreateDXGIFactory, bit1=CreateDXGIFactory1, bit2=CreateDXGIFactory2
// dxgi.dll export mask: bit0=CreateDXGIFactory, bit1=CreateDXGIFactory1, bit2=CreateDXGIFactory2
    std::uint32_t exportMask = 0;
    if (create0Installed) exportMask |= 0x01u;
    if (create1Installed) exportMask |= 0x02u;
    if (create2Installed) exportMask |= 0x04u;
    g_dxgiExportHookStatusMask.store(exportMask, std::memory_order_release);

// sl.interposer.dll 导出掩码，位定义同上
// sl.interposer.dll export mask, same bit layout as above
    std::uint32_t streamlineExportMask = 0;
    const HMODULE streamline = GetModuleHandleW(L"sl.interposer.dll");
    g_streamlineExportHookAttemptModule.store(streamline,
                                              std::memory_order_release);
    if (streamline) {
        if (!g_streamlineRetained && !GetModuleHandleExW(0, L"sl.interposer.dll", &g_streamlineRetained)) return false;
        const FARPROC sl0 = GetProcAddress(streamline, "CreateDXGIFactory");
        const FARPROC sl1 = GetProcAddress(streamline, "CreateDXGIFactory1");
        const FARPROC sl2 = GetProcAddress(streamline, "CreateDXGIFactory2");
        if (install(
                &g_createStreamlineDxgiFactoryExportHook, sl0,
                FunctionToPointer(&CreateDxgiFactoryExportHook<g_originalCreateStreamlineDxgiFactory>),
                reinterpret_cast<PVOID*>(
                    &g_originalCreateStreamlineDxgiFactory))) {
            streamlineExportMask |= 0x01u;
        }
        if (install(
                &g_createStreamlineDxgiFactory1ExportHook, sl1,
                FunctionToPointer(&CreateDxgiFactoryExportHook<g_originalCreateStreamlineDxgiFactory1>),
                reinterpret_cast<PVOID*>(
                    &g_originalCreateStreamlineDxgiFactory1))) {
            streamlineExportMask |= 0x02u;
        }
        if (install(
                &g_createStreamlineDxgiFactory2ExportHook, sl2,
                FunctionToPointer(&CreateDxgiFactory2ExportHook<g_originalCreateStreamlineDxgiFactory2>),
                reinterpret_cast<PVOID*>(
                    &g_originalCreateStreamlineDxgiFactory2))) {
            streamlineExportMask |= 0x04u;
        }
    }
    g_streamlineDxgiExportHookStatusMask.store(streamlineExportMask,
                                               std::memory_order_release);
    if (streamline && streamlineExportMask == 0) {
        LogWarn("streamline_export_hooks_unavailable=1; "
                "retry_same_module=0");
    }

    // 同提供者 Factory 探测：优先 Streamline，无则系统 DXGI（只探测 Factory，不创建设备或交换链）
    // Same-provider factory probe: prefer Streamline, else system DXGI (probe the factory only; never create a device or swap chain)
    IDXGIFactory2* probeFactory = nullptr;
    HRESULT probeResult = E_NOINTERFACE;
    if (streamlineExportMask != 0) {
        if (g_originalCreateStreamlineDxgiFactory1) {
            probeResult = g_originalCreateStreamlineDxgiFactory1(
                __uuidof(IDXGIFactory2),
                reinterpret_cast<void**>(&probeFactory));
        } else if (g_originalCreateStreamlineDxgiFactory2) {
            probeResult = g_originalCreateStreamlineDxgiFactory2(
                0, __uuidof(IDXGIFactory2),
                reinterpret_cast<void**>(&probeFactory));
        } else if (g_originalCreateStreamlineDxgiFactory) {
            probeResult = g_originalCreateStreamlineDxgiFactory(
                __uuidof(IDXGIFactory2),
                reinterpret_cast<void**>(&probeFactory));
        }
    } else {
        probeResult = CreateDXGIFactory1(
            __uuidof(IDXGIFactory2), reinterpret_cast<void**>(&probeFactory));
    }
    g_dxgiFactoryProbeResult.store(probeResult, std::memory_order_release);
    if (SUCCEEDED(probeResult) && probeFactory) {
        InstallReturnedFactoryHooks(probeFactory);
        probeFactory->Release();
    }

    LogInfo("DXGI Present bootstrap hooks installed (dxgi_mask=0x%x, "
            "streamline_mask=0x%x, factory_method_mask=0x%x)",
            exportMask, streamlineExportMask,
            g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire));

    return g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire) !=
        0 ||
        exportMask != 0 || streamlineExportMask != 0;
}

} // namespace

// 单例访问
// Singleton accessor
DxgiPresentHookEngine& DxgiPresentHookEngine::Instance() {
    static auto* s_instance = new DxgiPresentHookEngine;
    return *s_instance;
}

// 启动钩子引擎：保存回调、重置状态、初始化 MinHook 并安装 factory 导出钩子
// Start the hook engine: store callbacks, reset state, initialize MinHook, and install factory export hooks
bool DxgiPresentHookEngine::Start(HMODULE selfModule,
                                  PresentFramePrepareCallback prepareCb,
                                  PresentRenderCallback renderCb,
                                  PresentRequestCloseCallback closeCb) {
    g_selfModule = selfModule;
    g_prepareCb = std::move(prepareCb);
    g_renderCb = std::move(renderCb);
    g_closeCb = std::move(closeCb);
    g_firstCaptureLogged.store(false, std::memory_order_release);
    g_presentRendererResizeState.store(PresentRendererResizeState::Idle,
                                       std::memory_order_release);
    g_rendererRetryAfterTick.store(0, std::memory_order_release);
    g_presentHookReady.store(0, std::memory_order_release);
    SetRuntimeHooksTeardownState(kRuntimeHooksActive);

    const MH_STATUS mhInit = MH_Initialize();
    if (mhInit != MH_OK && mhInit != MH_ERROR_ALREADY_INITIALIZED) {
        LogWarn("MH_Initialize failed: %d", static_cast<int>(mhInit));
        return false;
    }

    StartModuleNotifications();
    return InstallDxgiFactoryExportHooks();
}

// 轮询晚加载的 Streamline：sl.interposer.dll 新出现且其导出钩子未装时补装
// Poll for late-loaded Streamline: install its export hooks if sl.interposer.dll newly appeared and they are missing
HANDLE DxgiPresentHookEngine::ModuleNotificationEvent() const noexcept { return g_moduleWake; }

void DxgiPresentHookEngine::PollLateLoadedStreamline() {
    if (!IsRuntimeHooksActive()) return;
    if (g_streamlineDxgiExportHookStatusMask.load(std::memory_order_acquire) !=
        0) {
        return;
    }
    // 每个模块句柄只尝试一次：导出缺失或安装失败时不再反复重跑整套安装
    // Try each module handle once: when exports are missing or the install failed, do not rerun the whole install again and again
    const HMODULE streamline = GetModuleHandleW(L"sl.interposer.dll");
    if (streamline &&
        streamline != g_streamlineExportHookAttemptModule.load(
                          std::memory_order_acquire)) {
        InstallDxgiFactoryExportHooks();
    }
}

// 获取已捕获的游戏窗口句柄
// Get the captured game window handle
HWND DxgiPresentHookEngine::GetCapturedGameWindow() const noexcept {
    return g_overlayGameWindow.load(std::memory_order_acquire);
}

// 交换链上是否已安装 Present 钩子
// Whether Present hooks are installed on a swap chain
bool DxgiPresentHookEngine::IsSwapChainHooked() const noexcept {
    return g_presentHookReady.load(std::memory_order_acquire) != 0;
}

// dxgi.dll 导出钩子状态掩码
// dxgi.dll export hook status mask
std::uint32_t DxgiPresentHookEngine::GetDxgiExportHookMask() const noexcept {
    return g_dxgiExportHookStatusMask.load(std::memory_order_acquire);
}

// Streamline 导出钩子状态掩码
// Streamline export hook status mask
std::uint32_t DxgiPresentHookEngine::GetStreamlineExportHookMask()
    const noexcept {
    return g_streamlineDxgiExportHookStatusMask.load(std::memory_order_acquire);
}

// factory 方法钩子状态掩码
// factory method hook status mask
std::uint32_t DxgiPresentHookEngine::GetFactoryMethodHookMask() const noexcept {
    return g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire);
}

// swap chain 方法钩子状态掩码
// swap-chain method hook status mask
std::uint32_t DxgiPresentHookEngine::GetSwapChainHookMask() const noexcept {
    return g_dxgiSwapChainHookStatusMask.load(std::memory_order_acquire);
}

// 获取当前色彩模式：0=SDR, 1=scRGB (FP16), 2=HDR10_PQ (10-bit)
// Get current color mode: 0=SDR, 1=scRGB (FP16), 2=HDR10_PQ (10-bit)
int DxgiPresentHookEngine::GetColorMode() const noexcept {
    return g_backend.GetColorMode();
}

// 获取 HDR 参考白电平亮度（nits）
// Get HDR reference paper white luminance (in nits)
float DxgiPresentHookEngine::GetPaperWhiteNits() const noexcept {
    return g_backend.GetPaperWhiteNits();
}

// 查询最近一帧的呈现统计，空指针参数表示调用方不需要该项
// Query the latest present statistics, a null argument means the caller does not need that value
void DxgiPresentHookEngine::GetFrameStats(std::uint64_t* out_frame_index, std::int64_t* out_present_qpc,
                                          double* out_qpc_frequency, float* out_frame_seconds) const noexcept {
    if (out_frame_index) *out_frame_index = g_presentFrameIndex.load(std::memory_order_acquire);
    if (out_present_qpc) *out_present_qpc = g_presentQpc.load(std::memory_order_acquire);
    if (out_qpc_frequency) *out_qpc_frequency = g_presentQpcFrequency.load(std::memory_order_acquire);
    if (out_frame_seconds) *out_frame_seconds = g_presentFrameSeconds.load(std::memory_order_acquire);
}

// 读取呈现后端绑定状态：只读取发布会话的标量，不触碰正在重建的 GPU 资源
// Read the present-backend binding state: only published scalars, never GPU resources being rebuilt
DxgiPresentHookEngine::BackendSnapshot DxgiPresentHookEngine::GetBackendSnapshot() const noexcept {
    BackendSnapshot snapshot;
    snapshot.bound = g_backend.IsBound();
    snapshot.d3d12 = g_backend.IsD3D12();
    snapshot.width = g_backend.GetWidth();
    snapshot.height = g_backend.GetHeight();
    snapshot.color_mode = g_backend.GetColorMode();
    snapshot.paper_white_nits = g_backend.GetPaperWhiteNits();
    snapshot.gpu_submit_failed = g_backend.IsGpuSubmitFailed();
    return snapshot;
}

// 停止钩子引擎：逆序卸载全部钩子、等待回调排空、释放后端与捕获表
// Stop the hook engine: uninstall all hooks in reverse order, drain in-flight callbacks, release the backend and capture table
bool DxgiPresentHookEngine::Stop() {
    if (GetRuntimeHooksTeardownState() != kRuntimeHooksActive) return GetRuntimeHooksTeardownState() == kRuntimeHooksTornDown;

    g_presentHookReady.store(0, std::memory_order_release);
    g_presentRendererResizeState.store(PresentRendererResizeState::Idle,
                                       std::memory_order_release);
    SetRuntimeHooksTeardownState(kRuntimeHooksTeardownStarted);
    StopModuleNotifications();
    std::lock_guard bootstrapLock(g_bootstrapMutex);

    // 消费者 → 提供者逆序卸载（对齐 CrimsonRoute UninstallPresentHooks）
    // Uninstall hooks in reverse consumer-to-provider order (aligned with CrimsonRoute UninstallPresentHooks)
    std::vector<FunctionHook*> runtimeHooks = {
        &g_createStreamlineDxgiFactory2ExportHook,
        &g_createStreamlineDxgiFactory1ExportHook,
        &g_createStreamlineDxgiFactoryExportHook,
        &g_createDxgiFactory2ExportHook,
        &g_createDxgiFactory1ExportHook,
        &g_createDxgiFactoryExportHook,
    };
    Resize1Hooks::AppendHooks(runtimeHooks);
    ResizeHooks::AppendHooks(runtimeHooks);
    ColorHooks::AppendHooks(runtimeHooks);
    Present1Hooks::AppendHooks(runtimeHooks);
    PresentHooks::AppendHooks(runtimeHooks);
    CompositionFactoryHooks::AppendHooks(runtimeHooks);
    CoreFactoryHooks::AppendHooks(runtimeHooks);
    HwndFactoryHooks::AppendHooks(runtimeHooks);
    FactoryHooks::AppendHooks(runtimeHooks);
    // 先禁用（不再有新调用进入），再等在途回调排空，最后才释放 trampoline：
    // 在途的 Present 回调在渲染后仍会经 trampoline 调用原函数，提前释放会跳进已释放内存。
    // Disable first (no new entries), then drain in-flight callbacks, and only then free the trampolines:
    // an in-flight Present callback still calls the original through its trampoline after rendering, so freeing early jumps into freed memory.
    const bool hooksDisabled = DisableFunctionHooks(runtimeHooks);
    if (!hooksDisabled) {
        LogError("runtime_hook_disable_failed=1; unload_safe=0");
    }

    const bool callbacksDrained = WaitForRuntimeHookCallsToDrain(5000);
    if (!callbacksDrained) {
        LogError("runtime_hook_callbacks_not_quiescent=1; active=%u; "
                 "unload_safe=0",
                 GetActiveRuntimeHookCallCount());
    }

    // 未排空时保留已禁用的 trampoline（宁可泄漏也不在运行线程下释放）
    // If not drained, keep the disabled trampolines allocated (leak rather than free under a running thread)
    bool hooksRemoved = false;
    if (hooksDisabled && callbacksDrained) {
        hooksRemoved = RemoveFunctionHooks(runtimeHooks);
        if (!hooksRemoved) {
            LogError("runtime_hook_remove_failed=1; unload_safe=0");
        }
    } else {
        LogError("runtime_hook_trampolines_kept=1; unload_safe=0");
    }

    if (!hooksRemoved || !callbacksDrained) return false;

    {
        // 渲染锁限时获取：未排空时在途渲染可能仍持锁，拿不到就跳过释放，避免关闭无限阻塞
        // Take the render lock with a bound: an in-flight render may still hold it when not drained, so skip the release instead of blocking shutdown forever
        std::unique_lock<std::mutex> lock(g_overlayRenderMutex, std::defer_lock);
        const ULONGLONG lockStart = GetTickCount64();
        while (!lock.try_lock()) {
            if (GetTickCount64() - lockStart >= 2000) break;
            Sleep(1);
        }
        if (!lock.owns_lock()) return false;
        const auto gpuStart = GetTickCount64();
        while (!g_backend.TryReleaseGpuResourcesWithoutWait()) {
            if (GetTickCount64() - gpuStart >= 5000) return false;
            Sleep(1);
        }
        g_backend.ReleaseAll();
    }
    {
        std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
        for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
            SafeRelease(&captured.commandQueue);
            ReleaseCapturedPresentQueues(&captured);
            captured = {};
        }
    }

    g_dxgiExportHookStatusMask.store(0, std::memory_order_release);
    g_streamlineDxgiExportHookStatusMask.store(0, std::memory_order_release);
    g_streamlineExportHookAttemptModule.store(nullptr,
                                              std::memory_order_release);
    g_dxgiFactoryMethodHookStatusMask.store(0, std::memory_order_release);
    g_dxgiSwapChainHookStatusMask.store(0, std::memory_order_release);
    g_presentColorSpaceHintSwapChain.store(nullptr, std::memory_order_release);
    g_presentColorSpaceHint.store(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709,
                                  std::memory_order_release);
    g_presentColorSpaceHintValid.store(0, std::memory_order_release);
    g_overlayGameWindow.store(nullptr, std::memory_order_release);
    g_prepareCb = nullptr;
    g_renderCb = nullptr;
    g_closeCb = nullptr;

    SetRuntimeHooksTeardownState(kRuntimeHooksTornDown);

    if (g_streamlineRetained) { FreeLibrary(g_streamlineRetained); g_streamlineRetained = nullptr; }
    return true;
}

#ifdef CMM_UNIT_TESTS
namespace testing {

// 测试入口：转发到内部的窗口锁定规则
// Test entry: forwards to the internal window latch rule
bool ShouldReplaceOverlayGameWindow(HWND latched, HWND candidate,
                                    bool candidateCaptured) {
    return cmm::hook::ShouldReplaceOverlayGameWindow(latched, candidate,
                                                     candidateCaptured);
}

// 测试入口：清空捕获表
// Test entry: clear the capture table
void ResetCapturedSwapChains() {
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    for (CapturedD3D12Queue& captured : g_capturedD3D12Queues)
        ClearCapturedD3D12Queue(&captured);
    g_nextCapturedD3D12QueueSlot = 0;
}

// 测试入口：按真实捕获路径的选槽规则登记一条交换链；指针只作占位标记，从不解引用
// Test entry: register a swap chain through the real capture slot rule; the pointer is only an occupancy marker and is never dereferenced
void RegisterCapturedSwapChain(std::uintptr_t identity, HWND outputWindow) {
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    CapturedD3D12Queue* destination =
        ClaimCapturedD3D12QueueSlotLocked(identity, 0, 0, outputWindow);
    ClearCapturedD3D12Queue(destination);
    destination->appSwapChain = reinterpret_cast<IDXGISwapChain*>(identity);
    destination->appSwapChainIdentity = identity;
    destination->outputWindow = outputWindow;
}

// 测试入口：统计指定窗口的捕获记录数
// Test entry: count capture records for a window
std::size_t CountCapturedSwapChainsForWindow(HWND outputWindow) {
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    return static_cast<std::size_t>(std::count_if(
        g_capturedD3D12Queues.begin(), g_capturedD3D12Queues.end(),
        [outputWindow](const CapturedD3D12Queue& captured) {
            return captured.outputWindow == outputWindow;
        }));
}

// 测试入口：模拟 ResizeBuffers1 写入逐缓冲队列（队列为空指针占位）
// Test entry: simulate ResizeBuffers1 storing per-back-buffer queues (null queue placeholders)
void StoreResizePresentQueues(std::uintptr_t identity, bool valid,
                              unsigned bufferCount) {
    std::array<ID3D12CommandQueue*, kMaxPresentQueues> verified{};
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (identity == 0 || captured.appSwapChainIdentity != identity)
            continue;
        StoreResizePresentQueuesLocked(&captured, valid, bufferCount,
                                       verified);
        return;
    }
}

// 测试入口：读取记录当前使用的队列来源
// Test entry: read which queue source a record currently uses
int CapturedPresentQueueOverride(std::uintptr_t identity) {
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    for (const CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (identity != 0 && captured.appSwapChainIdentity == identity)
            return captured.presentQueueOverrideObserved ? 1 : 0;
    }
    return -1;
}

} // namespace testing
#endif

} // namespace cmm::hook
