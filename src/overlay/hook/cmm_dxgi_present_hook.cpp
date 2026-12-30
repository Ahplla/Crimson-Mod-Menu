#include "cmm_frame_stats.h"
// DXGI Present 钩子引擎实现：钩住 factory 导出与 swap chain vtable，捕获游戏交换链并在 Present 时渲染叠加层
// DXGI Present hook engine: hooks factory exports and swap-chain vtables, captures the game swap chain, and renders the overlay during Present
#include "cmm_dxgi_present_hook.h"
#include "cmm_function_hooks.h"
#include "cmm_method_hook_pool.h"
#include "../../core/cmm_log.h"
#include "../../core/cmm_diagnostics.h"
#include "../../core/cmm_game_session.h"
#include "../../core/cmm_com_release.h"
#include "../../core/cmm_dxgi_module.h"

#include <MinHook.h>
#include <wrl/client.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstring>
#include <mutex>
#include <optional>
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
constexpr std::size_t kMaxPresentQueues = DXGI_MAX_SWAP_CHAIN_BUFFERS;

struct ResizeQueues {
    bool observed = false;
    UINT count = 0;
    std::array<Microsoft::WRL::ComPtr<ID3D12CommandQueue>, kMaxPresentQueues> buffers{};
};

// 在捕获时取得接口。轮询只复制槽位地址，不能让后台快照延长交换链的生命周期。
// Resolve interfaces at capture. Polling copies slot addresses only, so a worker
// snapshot can never keep the old flip chain alive across a factory call.
struct SwapChainWatch {
    Microsoft::WRL::ComPtr<IDXGISwapChain> chain;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> separate1;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> separate3;
    bool has1 = false;
    bool has3 = false;

    void AttachViews(IDXGISwapChain* source) {
        chain = source;
        has1 = SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&separate1))) && separate1;
        has3 = SUCCEEDED(source->QueryInterface(IID_PPV_ARGS(&separate3))) && separate3;
        // 同址接口共用一个引用，独立的代理接口各自保留。
        // Keep one reference for aliased views and own distinct proxy views separately.
        if (separate1.Get() == source) separate1.Reset();
        if (separate3.Get() == source) separate3.Reset();
    }
};

// 单条交换链的捕获记录：app/native/hook 三个身份、输出窗口与 D3D12 命令队列（创建期队列或逐缓冲队列）
// Capture record for one swap chain: app/native/hook identities, output window, and the D3D12 command queue(s)
struct CapturedD3D12Queue {
    SwapChainWatch appWatch;
    SwapChainWatch nativeWatch;
    std::uint64_t replacing = 0;
    NativePresentActivity activity;
    std::uintptr_t appSwapChainIdentity = 0;
    std::uintptr_t nativeSwapChainIdentity = 0;
    std::uintptr_t hookSwapChainIdentity = 0;
    HWND outputWindow = nullptr;
    ID3D12CommandQueue* commandQueue = nullptr;
    // 帧生成代理底层真实交换链对应的 DIRECT 队列（用于后置合成，避免在游戏主队列上误操作底层后缓冲）
    // DIRECT command queue belonging to the frame-generation proxy's underlying real swap chain (used for post-FG compositing without touching its back buffers on the game queue)
    ID3D12CommandQueue* nativeCommandQueue = nullptr;
    // 该交换链来自 Intel XeSS-FG 代理（libxess_fg.dll）：未激活后置合成时禁止向代理链提交 D3D12 绘制，防止触发 0x887A002B
    // True when this swap chain is an Intel XeSS-FG proxy (libxess_fg.dll): skip D3D12 app-chain submit while post-FG is inactive to prevent 0x887A002B
    bool isXefgProxy = false;
    // 缓存 app 链与配对原生链是否共享同一 ID3D12Device（用于决定能否走 pre_fg，避免每帧热路径查询 COM）
    // Cached flag indicating whether the app chain and paired native chain share the same ID3D12Device (gates pre_fg without per-frame COM queries)
    bool sameDeviceForPreFg = false;
    ResizeQueues appResize;
    ResizeQueues nativeResize;

    ResizeQueues* ForChain(std::uintptr_t identity) {
        if (!identity) return nullptr;
        if (identity == appSwapChainIdentity || identity == hookSwapChainIdentity) return &appResize;
        return identity == nativeSwapChainIdentity ? &nativeResize : nullptr;
    }
};

// 保护捕获表的互斥锁、环形槽位数组（进程期分配，避免 ExitProcess 静态析构在加载器锁内释放交换链）与下一个写入槽位下标
// Mutex guarding the capture table, the process-lifetime ring-buffer slot array (avoids releasing swap chains under the loader lock during ExitProcess), and the next write slot index
std::mutex g_capturedD3D12QueueMutex;
auto& g_capturedD3D12Queues = *new std::array<CapturedD3D12Queue, kMaxCapturedQueues>{};
std::size_t g_nextCapturedD3D12QueueSlot = 0;

// 应用链与内部链的 ResizeBuffers1 队列相互独立。不能按窗口猜测队列。
// Resolve the presenting chain by identity. A proxy can share its window with a different queue.
// 任意重建或队列更换使在途选择失效，提交时无需再锁捕获表。
// Conservatively invalidate outstanding selections on any recapture or remap.
// Validation on the submit path never waits for the capture mutex.
std::atomic<std::uint64_t> g_captureRevision{1};

PresentTarget SelectPresentTarget(IDXGISwapChain* swapChain, std::uintptr_t identity) {
    PresentTarget target;
    target.chain = swapChain;
    if (!swapChain || !identity) return target;
    std::optional<ResizeQueues> perBuffer;
    {
        std::unique_lock lock(g_capturedD3D12QueueMutex, std::try_to_lock);
        if (!lock) return {};
        for (auto& captured : g_capturedD3D12Queues) {
            const auto* resize = captured.ForChain(identity);
            if (!resize) continue;
            if (captured.replacing) return {};
            target.revision = g_captureRevision.load(std::memory_order_acquire);
            target.native = resize == &captured.nativeResize;
            target.perBuffer = resize->observed;
            if (resize->observed) perBuffer = *resize;
            else target.queue = target.native ? captured.nativeCommandQueue : captured.commandQueue;
            break;
        }
    }
    if (!target.queue && !perBuffer) return target;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&target.chain3))) || !target.chain3) {
        target.queue.Reset();
        return target;
    }
    target.index = target.chain3->GetCurrentBackBufferIndex();
    if (perBuffer && target.index < perBuffer->count && target.index < perBuffer->buffers.size())
        target.queue = std::move(perBuffer->buffers[target.index]);
    if (target.queue && !QueueMatchesSwapChainDevice(swapChain, target.queue.Get()))
        target.queue.Reset();
    return target;
}

// 将淘汰的记录移出捕获表，在锁外释放 COM 引用，避免代理析构时重入。
// Declare before the lock. A proxy may reenter DXGI during its final Release.
// One claim can evict every slot and then select an empty destination.
void ForgetCreatedQueue(std::uintptr_t identity);

struct RetiredCaptures {
    std::array<CapturedD3D12Queue, kMaxCapturedQueues + 1> entries{};
    std::size_t count = 0;
    void Take(CapturedD3D12Queue& capture) {
        g_captureRevision.fetch_add(1, std::memory_order_release);
        std::swap(entries[count++], capture);
    }
    ~RetiredCaptures() {
        for (std::size_t i = 0; i < count; ++i) {
            ForgetCreatedQueue(entries[i].appSwapChainIdentity);
            ForgetCreatedQueue(entries[i].nativeSwapChainIdentity);
            ForgetCreatedQueue(entries[i].hookSwapChainIdentity);
            SafeRelease(&entries[i].commandQueue);
            SafeRelease(&entries[i].nativeCommandQueue);
        }
    }
};

// 为新捕获的交换链选槽位（调用方持锁）：同一 HWND 同时只能有一条 flip 交换链，因此同窗口的旧记录与窗口已销毁的记录一律淘汰并释放队列引用
// Pick the slot for a newly captured swap chain (caller holds the lock): an HWND carries only one flip swap chain at a time, so older records for the same window and records whose window is gone are evicted and their queue references released
CapturedD3D12Queue* ClaimCapturedD3D12QueueSlotLocked(
    std::uintptr_t appSwapChainIdentity, std::uintptr_t nativeSwapChainIdentity,
    std::uintptr_t hookSwapChainIdentity, HWND outputWindow, RetiredCaptures& retired) {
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
            retired.Take(captured);
        }
    }
    if (!destination) {
        for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
            if (!captured.appSwapChainIdentity && !captured.nativeSwapChainIdentity &&
                !captured.hookSwapChainIdentity) {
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

// 验证失败时保留“已替换”状态，避免回退到旧队列。
// An invalid replacement must suppress submission until a valid resize or recapture.
bool StoreResizePresentQueues(std::uintptr_t identity, ResizeQueues next) {
    std::lock_guard lock(g_capturedD3D12QueueMutex);
    for (auto& captured : g_capturedD3D12Queues) {
        if (auto* state = captured.ForChain(identity)) {
            g_captureRevision.fetch_add(1, std::memory_order_release);
            std::swap(*state, next);
            return true;
        }
    }
    return false;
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

// 交换链钩子状态位：Present、Present1、两种 Resize 入口以及颜色空间通知
// Swap-chain hook status bits: Present, Present1, both resize entries, and color-space notifications
constexpr std::uint32_t kSwapChainPresentHook = 0x01u;
constexpr std::uint32_t kSwapChainPresent1Hook = 0x02u;
constexpr std::uint32_t kSwapChainResizeHook = 0x04u;
constexpr std::uint32_t kSwapChainResize1Hook = 0x08u;
constexpr std::uint32_t kSwapChainColorHook = 0x10u;

// 判断钩子掩码能否承接完整呈现与 resize，而不是要求所有可选代理实现同时成功
// Whether the hook mask supports both presenting and resizing without requiring every optional proxy implementation
bool HasDrawableSwapChainHooks(std::uint32_t mask) noexcept {
    const bool present =
        (mask & (kSwapChainPresentHook | kSwapChainPresent1Hook)) != 0;
    const bool resize =
        (mask & (kSwapChainResizeHook | kSwapChainResize1Hook)) != 0;
    return present && resize;
}

// ===== 全局引擎状态 =====
// ===== Global engine state =====
// 叠加渲染后端实例
// Overlay render backend instance
PresentBackend& g_backend = *new PresentBackend;
// 帧生成使用独立队列时隔离两次提交的资源，不让队列互等。
// Isolate submission resources when frame generation uses distinct queues.
PresentBackend& g_preFgBackend = *new PresentBackend(PresentBackend::Role::PreFg);
ULONGLONG g_preFgRetryAfterTick = 0;
std::timed_mutex g_overlayRenderMutex;
std::atomic<bool> g_observeOnly{false};
bool g_retireBackend = false;
thread_local bool g_recordingOverlay = false;
struct RecordingScope {
    RecordingScope() { g_recordingOverlay = true; }
    ~RecordingScope() { g_recordingOverlay = false; }
    RecordingScope(const RecordingScope&) = delete;
    RecordingScope& operator=(const RecordingScope&) = delete;
};

std::mutex g_snapshotMutex;
DxgiPresentHookEngine::BackendSnapshot g_backendSnapshot;
struct PublishBackendOnExit {
    ~PublishBackendOnExit() {
        std::unique_lock lock(g_snapshotMutex, std::try_to_lock);
        if (!lock) return;
        g_backendSnapshot = {g_backend.IsBound(), g_backend.IsD3D12(), g_backend.GetWidth(),
            g_backend.GetHeight(), g_backend.GetColorMode(), g_backend.GetPaperWhiteNits(),
            g_backend.IsGpuSubmitFailed()};
    }
};
std::mutex g_factoryHookMutex;
std::mutex g_gameSwapChainHookMutex;

// 注入的帧准备/渲染/请求关闭回调
// Injected frame-prepare, render, and request-close callbacks
HMODULE g_selfModule = nullptr;
// 应用链之间不排队，原生链可以在窗口准备期间提交上一批绘制。
// Application frames never queue behind one another. Native submits can run during preparation.
std::mutex g_prepareCbMutex;
PresentFramePrepareCallback g_prepareCb;
PresentRenderCallback g_renderCb;
PresentPreFgHasLayersCallback g_hasPreFgLayersCb;
PresentRequestCloseCallback g_closeCb;
// 帧生成前直绘激活与回退原因的限频日志状态
// Rate-limited logging state for pre-FG activation and fallback reasons
std::atomic<bool> g_preFgActiveLogged{false};
std::atomic<std::uint32_t> g_preFgFallbackLoggedMask{0};
constexpr std::uint32_t kPreFgFallbackNoAppQueue = 0x01u;
constexpr std::uint32_t kPreFgFallbackIncompatible = 0x02u;
constexpr std::uint32_t kPreFgFallbackSubmitFailed = 0x04u;

// 前向声明交换链补装入口，供 Present 路径按需补齐钩子。
// Forward-declare the swap-chain installation entry so the Present path can complete hooks on demand.
bool InstallRealSwapChainHooks(IDXGISwapChain* swapChain, bool forceRetry);

// 交换链五个钩子槽位的当前目标地址；后台校验靠它判断虚表或槽位是否被帧生成代理改写
// Current target addresses of the five swap-chain hook slots; background verification uses them to detect vtable or slot rewrites by a frame-generation proxy
struct SwapChainHookSlots {
    const void* present = nullptr;
    const void* resize = nullptr;
    const void* present1 = nullptr;
    const void* resize1 = nullptr;
    const void* color = nullptr;
    bool operator==(const SwapChainHookSlots&) const = default;
};

// 每条交换链独立记录安装结果。创建时强制刷新，热路径只读取当前对象的虚表指针。
// Cache per chain and vtable. Factory captures always refresh even when an address is reused.
struct SwapChainHookCache {
    struct Entry {
        IDXGISwapChain* chain = nullptr;
        const void* table = nullptr;
        bool drawable = false;
        ULONGLONG retryAfter = 0;
        SwapChainHookSlots slots{};
    };
    std::array<Entry, kMaxCapturedQueues * 2> entries{};
    std::size_t next = 0;

    Entry* Find(IDXGISwapChain* chain, const void* table) {
        for (auto& entry : entries) {
            if (entry.chain == chain && entry.table == table) return &entry;
        }
        return nullptr;
    }

    void Record(IDXGISwapChain* chain, const void* table, bool drawable, ULONGLONG now,
                const SwapChainHookSlots& slots) {
        auto* entry = Find(chain, table);
        if (!entry) entry = &entries[next++ % entries.size()];
        *entry = {chain, table, drawable, drawable ? 0 : now + 1000, slots};
    }
};
SwapChainHookCache g_chainHooks; // g_gameSwapChainHookMutex

// 后台校验节拍与诊断限频状态
// Background verification cadence and diagnostic rate-limit state
std::atomic<ULONGLONG> g_swapChainIntegrityPollTick{0};
std::atomic<ULONGLONG> g_lastIntegrityPresentEntries{0};
std::atomic<ULONGLONG> g_swapChainRebindLogTick{0};
std::atomic<ULONGLONG> g_swapChainEntryLogTick{0};
std::atomic<ULONGLONG> g_swapChainSnapshotLogTick{0};

struct HookSnapshot {
    IDXGISwapChain* key = nullptr; // Opaque cache key. Never dereferenced after capture.
    std::uintptr_t identity = 0;
    const void* table = nullptr;
    SwapChainHookSlots slots{};
    std::uint64_t revision = 0;
};

void ReleasePresentRenderersForSwapChainReplacement(HWND window);

// 在工厂调用之前释放窗口对应的两条链，锁外执行最终 Release。
// Drop both sides before DXGI checks the HWND. Keep the queue mapping until
// the factory returns. If creation fails, a live Present can restore the watch.
std::uint64_t BeginWindowReplacement(HWND window) {
    if (!window || g_observeOnly.load(std::memory_order_acquire)) return 0;
    std::array<SwapChainWatch, 2 * kMaxCapturedQueues> dropped{};
    std::size_t count = 0;
    std::uint64_t ticket = 0;
    {
        std::lock_guard lock(g_capturedD3D12QueueMutex);
        for (auto& capture : g_capturedD3D12Queues) {
            if (capture.outputWindow != window || capture.replacing) continue;
            capture.activity = {};
            if (capture.appWatch.chain) dropped[count++] = std::move(capture.appWatch);
            if (capture.nativeWatch.chain) dropped[count++] = std::move(capture.nativeWatch);
            if (ticket == 0) {
                ticket = g_captureRevision.fetch_add(1, std::memory_order_acq_rel) + 1;
            }
            capture.replacing = ticket;
        }
    }
    if (ticket != 0) ReleasePresentRenderersForSwapChainReplacement(window);
    return ticket;
}

void FinishWindowReplacement(std::uint64_t ticket, bool created) {
    if (!ticket) return;
    RetiredCaptures retired;
    {
        std::lock_guard lock(g_capturedD3D12QueueMutex);
        for (auto& capture : g_capturedD3D12Queues) {
            if (capture.replacing != ticket) continue;
            capture.replacing = 0;
            if (created) retired.Take(capture);
            else g_captureRevision.fetch_add(1, std::memory_order_release);
        }
    }
}

// 工厂调用失败后，只能通过新回调传入的有效接口恢复观察，不能解引用缓存的地址。
// After a failed creation only a live callback can supply the interface again.
void RestoreWatch(IDXGISwapChain* chain, std::uintptr_t identity, std::uint64_t revision) {
    SwapChainWatch live;
    live.AttachViews(chain);
    std::unique_lock lock(g_capturedD3D12QueueMutex, std::try_to_lock);
    if (!lock || revision != g_captureRevision.load(std::memory_order_acquire)) return;
    for (auto& capture : g_capturedD3D12Queues) {
        if (capture.replacing) continue;
        auto* watch = identity == capture.appSwapChainIdentity ? &capture.appWatch :
                      identity == capture.nativeSwapChainIdentity ? &capture.nativeWatch : nullptr;
        if (watch && !watch->chain) {
            *watch = std::move(live);
            return;
        }
    }
}

std::atomic<int> g_resizeInProgress{0};
std::atomic<HWND> g_overlayGameWindow{nullptr};
std::atomic<ULONGLONG> g_rendererRetryAfterTick{0};

std::atomic<bool> g_firstCaptureLogged{false};

// 最近一帧的呈现统计：帧序号单调递增，QPC 在原 Present 之前读取，帧间隔用于帧率显示
// Latest present statistics: the frame index increases monotonically, the QPC is read before the original Present and the interval feeds the frame-rate display
FrameStats g_frameStats;

// 帧号计数器：每个被接受的呈现帧递增 1，只增不减，不受帧统计快照重置影响，供 get_frame_counter 读取
// Frame counter: incremented once per accepted present, only grows and is unaffected by frame-stats resets; read by get_frame_counter
std::atomic<std::uint64_t> g_presentedFrameCounter{0};

// 各层钩子安装状态掩码（位含义见各安装处注释）
// Per-layer hook installation status masks (bit meanings documented at the install sites)
std::atomic<std::uint32_t> g_dxgiExportHookStatusMask{0};
std::atomic<std::uint32_t> g_streamlineDxgiExportHookStatusMask{0};
std::atomic<std::uint32_t> g_dxgiFactoryMethodHookStatusMask{0};
std::atomic<std::uint32_t> g_dxgiSwapChainHookStatusMask{0};
std::atomic<HRESULT> g_dxgiFactoryProbeResult{E_NOINTERFACE};
// 上次检查的 sl.interposer.dll 模块句柄，用于识别模块卸载后重新加载
// Last inspected sl.interposer.dll module handle, used to detect a reload after unload
std::atomic<HMODULE> g_streamlineExportHookAttemptModule{nullptr};
std::atomic<ULONGLONG> g_streamlineFactoryRetryAfterTick{0};
std::atomic<std::uint32_t> g_streamlineUnavailableLoggedMask{0};
// 上次检查的 libxess_fg.dll 模块句柄与重试时间
// Last inspected libxess_fg.dll module handle and retry timestamp
std::atomic<HMODULE> g_xefgHookAttemptModule{nullptr};
std::atomic<ULONGLONG> g_xefgRetryAfterTick{0};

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
HMODULE g_xefgRetained = nullptr;
HMODULE g_dxgiRetained = nullptr;
bool g_nativeProbeAllowed = false;
std::mutex g_bootstrapMutex;
// 序列化引擎 Stop 调用：持锁期间观测到 TeardownStarted 只可能来自上一次失败的尝试，因此允许重试
// Serializes engine Stop calls: while this lock is held, an observed TeardownStarted state can only come from a previous failed attempt, so a retry is allowed
std::mutex g_engineStopMutex;

void NTAPI OnModuleLoaded(ULONG reason, const ModuleNotificationData* data, void*) {
    cmm::OnModuleLoadNotification(reason, data);
    if (reason != 1 || !data || !data->baseName || !data->baseName->Buffer) return;
    const auto matches = [&](const wchar_t* expected, std::size_t expectedLen) {
        if (data->baseName->Length != expectedLen * sizeof(wchar_t)) return false;
        for (std::size_t i = 0; i < expectedLen; ++i) {
            auto c = data->baseName->Buffer[i];
            if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
            if (c != expected[i]) return false;
        }
        return true;
    };
    constexpr wchar_t kStreamline[] = L"sl.interposer.dll";
    constexpr wchar_t kXefg[] = L"libxess_fg.dll";
    constexpr wchar_t kDxgi[] = L"dxgi.dll";
    if (!matches(kStreamline, std::size(kStreamline) - 1) &&
        !matches(kXefg, std::size(kXefg) - 1) &&
        !matches(kDxgi, std::size(kDxgi) - 1)) {
        return;
    }
    if (g_signalModuleEvent && g_moduleWake) g_signalModuleEvent(g_moduleWake, nullptr);
}

void StartModuleNotifications() {
    const auto ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto subscribe = reinterpret_cast<RegisterNotificationFn>(GetProcAddress(ntdll, "LdrRegisterDllNotification"));
    g_unregisterNotification = reinterpret_cast<UnregisterNotificationFn>(GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
    g_signalModuleEvent = reinterpret_cast<SignalEventFn>(GetProcAddress(ntdll, "NtSetEvent"));
    // 菜单可能晚于游戏初始化加载，先捕获最终库存再安装持续加载通知
    // The menu may load after game initialization, so capture the final inventory before installing continuing load notifications
    cmm::CaptureModuleInventory();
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
std::uintptr_t g_presentColorSpaceHintIdentity = 0;
std::atomic<int> g_presentColorSpaceHint{
    DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709};
std::atomic<int> g_presentColorSpaceHintValid{0};

// Present 钩子同交换链重入守卫与嵌套深度（允许外层应用交换链在同线程内调用底层真实交换链的 Present 以便执行后置合成，仅拦截同一交换链重入如 Present1 调 Present）
// Per-swap-chain Present re-entry guard and nesting depth (allows an outer application swap chain to invoke an inner real swap chain's Present on the same thread for post-FG compositing, blocking only same-swap-chain re-entry such as Present1 calling Present)
thread_local std::uintptr_t g_activePresentSwapChainIdentity = 0;
thread_local std::uintptr_t g_outerPresentSwapChainIdentity = 0;
thread_local int g_presentHookDepth = 0;
// Present 入口累计调用次数：宿主用它判断我们的钩子是否真的进入了调用链
// Cumulative Present entry count: the host uses it to tell whether our hook really enters the call chain
std::atomic<std::uint64_t> g_presentEntryCount{0};
std::atomic<bool> g_postFgLogged{false};
// CreateSwapChain 嵌套深度与内层代理交换链身份：帧生成层（OptiScaler、FSR3 FG、XeFG、Streamline）在游戏 CreateSwapChain 内创建的底层真交换链由内层路径识别并跳过捕获
// CreateSwapChain nesting depth and inner proxy swap-chain identity: underlying real swap chains created inside an outer CreateSwapChain by frame-generation layers (OptiScaler, FSR3 FG, XeFG, Streamline) are identified and skipped from capture
thread_local int g_createSwapChainDepth = 0;
thread_local std::uintptr_t g_nestedInternalSwapChainIdentity = 0;
thread_local IDXGISwapChain* g_nestedInternalSwapChain = nullptr;
thread_local ID3D12CommandQueue* g_nestedInternalQueue = nullptr;
std::atomic<bool> g_postFgOverlayReady{false};
// 记录配对原生链的活跃状态，实际提交位置由整帧偏好决定。
// Track activity of the paired native chain separately from the frame's placement.
std::atomic<int> g_postFgAppChainState{-1};
// 启动时间戳：用于延迟后的只读原生工厂回退探测，避免在 OptiScaler 或 Streamline 初始化之前抢先改写工厂虚表
// Startup timestamp: gates the delayed native-only factory fallback probe so we never patch factory vtables ahead of OptiScaler or Streamline
std::atomic<bool> g_isolatedComposition{false};
std::atomic<ULONGLONG> g_engineStartTick{0};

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
FunctionHook g_xefgInitFromSwapChainHook{};
FunctionHook g_xefgInitFromSwapChainDescHook{};
FunctionHook g_xefgGetSwapChainPtrHook{};
FunctionHook g_xefgDestroyHook{};

// 原始函数指针保存处（由 MinHook 在安装时填写）
// Saved original function pointers (filled by MinHook at install time)
CreateDxgiFactoryFn g_originalCreateDxgiFactory = nullptr;
CreateDxgiFactory1Fn g_originalCreateDxgiFactory1 = nullptr;
CreateDxgiFactory2Fn g_originalCreateDxgiFactory2 = nullptr;
CreateDxgiFactoryFn g_originalCreateStreamlineDxgiFactory = nullptr;
CreateDxgiFactory1Fn g_originalCreateStreamlineDxgiFactory1 = nullptr;
CreateDxgiFactory2Fn g_originalCreateStreamlineDxgiFactory2 = nullptr;

using XefgInitFromSwapChainFn = int(__cdecl*)(void*, ID3D12CommandQueue*, const void*);
using XefgInitFromSwapChainDescFn = int(__cdecl*)(void*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                  const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*,
                                                  ID3D12CommandQueue*, IDXGIFactory2*, const void*);
using XefgGetSwapChainPtrFn = int(__cdecl*)(void*, REFIID, void**);
using XefgDestroyFn = int(__cdecl*)(void*);

XefgInitFromSwapChainFn g_originalXefgInitFromSwapChain = nullptr;
XefgInitFromSwapChainDescFn g_originalXefgInitFromSwapChainDesc = nullptr;
XefgGetSwapChainPtrFn g_originalXefgGetSwapChainPtr = nullptr;
XefgDestroyFn g_originalXefgDestroy = nullptr;

// 按 XeSS-FG 交换链句柄键控的状态记录，支持多实例并在 xefgSwapChainDestroy 时清理
// Per-handle XeSS-FG context state table supporting multiple handles and cleanup on xefgSwapChainDestroy
struct XefgContextEntry {
    void* handle = nullptr;
    HWND window = nullptr;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    Microsoft::WRL::ComPtr<IDXGISwapChain> nestedSwapChain;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> nestedQueue;
    std::uintptr_t nestedIdentity = 0;
};
std::mutex g_xefgStateMutex;
using XefgContexts = std::array<XefgContextEntry, 16>;
auto& g_xefgContexts = *new XefgContexts{};

// 记录每次 CreateSwapChain* 返回的交换链身份与其传入的 DIRECT 命令队列，供嵌套呈现自动配对使用
// Record each CreateSwapChain* swap-chain identity and its supplied DIRECT command queue for nested-Present auto-pairing
struct CreatedSwapChainQueueEntry {
    std::uintptr_t swapChainIdentity = 0;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
};
std::mutex g_createdSwapChainQueuesMutex;
std::vector<CreatedSwapChainQueueEntry> g_createdSwapChainQueues;

void RecordCreatedSwapChainQueue(IDXGISwapChain* swapChain, IUnknown* device) {
    if (!swapChain || !device) return;
    const std::uintptr_t identity = CanonicalComIdentityToken(swapChain);
    if (identity == 0) return;
    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(ID3D12CommandQueue),
                                      reinterpret_cast<void**>(&queue))) ||
        !queue) {
        return;
    }
    if (ID3D12CommandQueue* unwrapped = TryUnwrapStreamlineNativeInterface(queue)) {
        queue->Release();
        queue = unwrapped;
    }
    if (queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT ||
        !QueueMatchesSwapChainDevice(swapChain, queue)) {
        queue->Release();
        return;
    }
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> incoming, retired;
    incoming.Attach(queue);
    std::lock_guard lock(g_createdSwapChainQueuesMutex);
    for (auto& entry : g_createdSwapChainQueues) {
        if (entry.swapChainIdentity == identity) {
            entry.queue.Swap(incoming);
            return;
        }
    }
    if (g_createdSwapChainQueues.size() >= 32) {
        retired = std::move(g_createdSwapChainQueues.front().queue);
        g_createdSwapChainQueues.erase(g_createdSwapChainQueues.begin());
    }
    g_createdSwapChainQueues.push_back({identity, std::move(incoming)});
}

void ForgetCreatedQueue(std::uintptr_t identity) {
    if (!identity) return;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> retired;
    std::lock_guard lock(g_createdSwapChainQueuesMutex);
    for (auto it = g_createdSwapChainQueues.begin(); it != g_createdSwapChainQueues.end(); ++it) {
        if (it->swapChainIdentity != identity) continue;
        retired = std::move(it->queue);
        g_createdSwapChainQueues.erase(it);
        break;
    }
}

struct RetiredNativePair {
    SwapChainWatch watch;
    ResizeQueues resize;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    std::uintptr_t identity = 0;

    void Take(CapturedD3D12Queue& capture) {
        identity = capture.nativeSwapChainIdentity;
        resize = std::exchange(capture.nativeResize, ResizeQueues{});
        watch = std::move(capture.nativeWatch);
        queue.Attach(std::exchange(capture.nativeCommandQueue, nullptr));
    }

    ~RetiredNativePair() { ForgetCreatedQueue(identity); }
};

void ClearCreatedQueues() {
    std::vector<CreatedSwapChainQueueEntry> retired;
    std::lock_guard lock(g_createdSwapChainQueuesMutex);
    retired.swap(g_createdSwapChainQueues);
}

ID3D12CommandQueue* FindCreatedSwapChainQueue(std::uintptr_t swapChainIdentity) {
    if (swapChainIdentity == 0) return nullptr;
    std::unique_lock lock(g_createdSwapChainQueuesMutex, std::try_to_lock);
    if (!lock) return nullptr;
    for (const auto& entry : g_createdSwapChainQueues) {
        if (entry.swapChainIdentity == swapChainIdentity && entry.queue) {
            entry.queue->AddRef();
            return entry.queue.Get();
        }
    }
    return nullptr;
}
// 只按精确句柄操作。锁内交换所有权，锁外销毁旧条目，避免最终释放时重入。
// Match exact handles. Swap ownership under the lock and run final releases outside it.
void StoreXefgContext(void* handle, HWND window, ID3D12CommandQueue* queue, bool includeNested) {
    if (!handle || !queue) return;
    XefgContextEntry next;
    next.handle = handle;
    next.window = window;
    next.queue.Attach(TryUnwrapStreamlineNativeInterface(queue));
    if (!next.queue) next.queue = queue;
    if (includeNested && g_nestedInternalSwapChain && g_nestedInternalSwapChainIdentity) {
        next.nestedSwapChain = g_nestedInternalSwapChain;
        next.nestedQueue = g_nestedInternalQueue;
        next.nestedIdentity = g_nestedInternalSwapChainIdentity;
    }
    std::lock_guard lock(g_xefgStateMutex);
    XefgContextEntry* empty = nullptr;
    for (auto& entry : g_xefgContexts) {
        if (entry.handle == handle) {
            std::swap(entry, next);
            return;
        }
        if (!entry.handle) empty = &entry;
    }
    if (empty) *empty = std::move(next);
}

XefgContextEntry ReadXefgContext(void* handle, HWND window) {
    if (!handle) return {};
    std::lock_guard lock(g_xefgStateMutex);
    for (auto& entry : g_xefgContexts) {
        if (entry.handle != handle) continue;
        if (window) entry.window = window;
        return entry;
    }
    return {};
}

HWND ReleaseXefgNestedChain(void* handle) {
    if (!handle) return nullptr;
    XefgContextEntry retired;
    std::lock_guard lock(g_xefgStateMutex);
    for (auto& entry : g_xefgContexts) {
        if (entry.handle != handle) continue;
        retired.nestedSwapChain = std::move(entry.nestedSwapChain);
        retired.nestedQueue = std::move(entry.nestedQueue);
        entry.nestedIdentity = 0;
        return entry.window;
    }
    return nullptr;
}

void RemoveXefgHandle(void* handle) {
    if (!handle) return;
    XefgContextEntry retired;
    std::lock_guard lock(g_xefgStateMutex);
    for (auto& entry : g_xefgContexts) {
        if (entry.handle != handle) continue;
        std::swap(entry, retired);
        return;
    }
}

void ClearXefgState() {
    XefgContexts retired{};
    std::lock_guard lock(g_xefgStateMutex);
    retired.swap(g_xefgContexts);
}

// 颜色通知可能从驱动内部重入。只交接数值，锁内不调用任何外部接口。
// A color notification may re-enter from the driver. Hand off values without calling external APIs under this lock.
std::mutex g_colorUpdateMutex;
std::atomic<bool> g_colorUpdatePending{false};
std::uintptr_t g_pendingColorChain = 0;
DXGI_COLOR_SPACE_TYPE g_pendingColor = DXGI_COLOR_SPACE_CUSTOM;

void ApplyPendingColor(std::uintptr_t identity, std::uintptr_t pairedIdentity) {
    if (!g_colorUpdatePending.load(std::memory_order_acquire)) return;
    DXGI_COLOR_SPACE_TYPE color;
    {
        std::unique_lock lock(g_colorUpdateMutex, std::try_to_lock);
        if (!lock || !g_colorUpdatePending.load(std::memory_order_relaxed)) return;
        if (g_pendingColorChain != identity && g_pendingColorChain != pairedIdentity) return;
        g_presentColorSpaceHintIdentity = g_pendingColorChain;
        color = g_pendingColor;
        g_colorUpdatePending.store(false, std::memory_order_release);
    }
    const bool supported = IsSupportedPresentColorSpace(color);
    g_presentColorSpaceHint.store(static_cast<int>(color), std::memory_order_release);
    g_presentColorSpaceHintValid.store(supported ? 1 : 0, std::memory_order_release);
    if (g_backend.RefreshBoundColorSpace(identity, color, supported) ||
        g_backend.RefreshBoundColorSpace(pairedIdentity, color, supported))
        g_postFgOverlayReady.store(false, std::memory_order_release);
}

// ===== Present 核心渲染与非阻塞状态维护 =====
// ===== Core Present rendering and non-blocking resize-state upkeep =====
// 后端提交失败必须等围栏完成后销毁，普通尺寸变化允许复用健康的管线。
// Drain a failed backend before reuse. Healthy pipelines survive ordinary resizes.
bool RecoverFailedBackend() {
    if (g_preFgBackend.IsGpuSubmitFailed()) g_preFgBackend.TryReleaseGpuResourcesWithoutWait();
    if (g_backend.IsGpuSubmitFailed() || g_retireBackend) {
        g_postFgOverlayReady.store(false, std::memory_order_release);
        if (!g_backend.TryReleaseGpuResourcesWithoutWait()) return false;
        g_retireBackend = false;
    }
    return true;
}

void ReleasePresentRenderersForSwapChainReplacement(HWND window) {
    if (g_recordingOverlay) return;
    RecordingScope recording;
    std::lock_guard lock(g_overlayRenderMutex);
    PublishBackendOnExit publish;
    if (g_preFgBackend.GetBoundWindow() == window) g_preFgBackend.ReleaseGpuResources(true);
    if (g_backend.GetBoundWindow() != window) return;
    g_postFgOverlayReady.store(false, std::memory_order_release);
    g_backend.ReleaseGpuResources(true);
    g_retireBackend = g_backend.IsBound();
}

void RecordApplicationFrame(std::uintptr_t identity, HWND window) {
    LARGE_INTEGER now{}, frequency{};
    FrameStats::Snapshot sample;
    const auto hwnd = reinterpret_cast<std::uintptr_t>(window);
    if (!QueryPerformanceCounter(&now) || !QueryPerformanceFrequency(&frequency) ||
        !g_frameStats.Record(identity, hwnd, hwnd, false, now.QuadPart, frequency.QuadPart, &sample)) return;
    g_presentedFrameCounter.fetch_add(1, std::memory_order_relaxed);
    Diagnostics::Instance().Tick(sample.index, sample.rawSeconds);
}

// 分开测量进入原始 Present 前的工作与原始调用耗时。外层原始调用可能包含嵌套呈现。
// Measure pre-Present work separately from the original call. Outer calls can include nested presents.
struct PresentTiming {
    using Clock = std::chrono::steady_clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    const bool enabled = Diagnostics::Instance().Enabled();
    const Clock::time_point start = enabled ? Clock::now() : Clock::time_point{};
    bool gameWindow = false;
    bool native = false;
    bool busy = false;
    Clock::duration prepare{};

    void Finish(Clock::time_point forwarded, UINT sync, UINT flags, HRESULT status) const {
        const auto end = Clock::now();
        const double overlayMs = Milliseconds(forwarded - start).count();
        const double originalMs = Milliseconds(end - forwarded).count();
        const double prepareMs = Milliseconds(prepare).count();
        struct Window {
            unsigned generation = 0;
            unsigned long long frames = 0, skipped = 0;
            Clock::time_point since{};
            double overlay = 0, original = 0, maxOverlay = 0, maxOriginal = 0, maxPrepare = 0;
            double peakBefore = 0, peakPrepare = 0;
            UINT peakSync = 0, peakFlags = 0;
            HRESULT peakStatus = S_OK;
            bool foreground = false;
            GameMenuState gameMenu = GameMenuState::Unknown;
        };
        static std::mutex mutex;
        static Window intervals[2];
        std::unique_lock lock(mutex, std::try_to_lock);
        if (!lock) return;
        auto& window = intervals[native ? 1 : 0];
        const auto& diagnostics = Diagnostics::Instance();
        const auto generation = diagnostics.SettingsGeneration();
        if (!window.frames || window.generation != generation) {
            window = {};
            window.generation = generation;
            window.since = start;
        }
        ++window.frames;
        window.skipped += busy;
        window.overlay += overlayMs;
        window.original += originalMs;
        window.maxOverlay = std::max(window.maxOverlay, overlayMs);
        window.maxPrepare = std::max(window.maxPrepare, prepareMs);
        // 将最慢的原始调用与同一帧的宿主耗时和返回状态配对。
        // Pair the slowest forwarded call with host timings and status from that exact frame.
        if (originalMs > window.maxOriginal) {
            window.maxOriginal = originalMs;
            window.peakBefore = overlayMs;
            window.peakPrepare = prepareMs;
            window.peakSync = sync;
            window.peakFlags = flags;
            window.peakStatus = status;
            window.foreground = GetForegroundWindow() == g_overlayGameWindow.load(std::memory_order_acquire);
            window.gameMenu = GetGameMenuState();
        }
        if (end - window.since < std::chrono::seconds(diagnostics.PeriodSeconds())) return;
        const auto result = std::exchange(window, Window{});
        lock.unlock();
        LogInfo("diag_present chain=%s calls=%llu lock_skips=%llu before_avg_ms=%.3f before_max_ms=%.3f "
                "prepare_max_ms=%.3f original_avg_ms=%.3f original_max_ms=%.3f "
                "peak_before_ms=%.3f peak_prepare_ms=%.3f peak_sync=%u peak_flags=0x%x peak_hr=0x%08lx "
                "peak_foreground=%d peak_game_menu=%s",
                native ? "inner" : "app", result.frames, result.skipped,
                result.overlay / result.frames, result.maxOverlay, result.maxPrepare,
                result.original / result.frames, result.maxOriginal, result.peakBefore, result.peakPrepare,
                result.peakSync, result.peakFlags, static_cast<unsigned long>(result.peakStatus), result.foreground,
                result.gameMenu == GameMenuState::Open ? "open" :
                result.gameMenu == GameMenuState::Closed ? "closed" : "unknown");
    }
};

void RenderPresentOverlay(IDXGISwapChain* swapChain, UINT flags, PresentTiming& timing) {
    if (!swapChain || (flags & DXGI_PRESENT_TEST) != 0 ||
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
    if (!gameWindow || swapChainWindow != gameWindow) {
        if (g_presentHookDepth > 1) {
            static std::atomic<bool> s_loggedNestedWindowMismatch{false};
            if (!s_loggedNestedWindowMismatch.exchange(true, std::memory_order_acq_rel)) {
                LogInfo("post_fg_nested_window_mismatch=1; sc_hwnd=0x%llx; game_hwnd=0x%llx; chain=0x%llx",
                        static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(swapChainWindow)),
                        static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(gameWindow)),
                        static_cast<unsigned long long>(CanonicalComIdentityToken(swapChain)));
            }
        }
        return;
    }

    // 识别交换链角色：应用边界交换链执行输入准备与 GPU 命令绘制；若存在独立的帧生成底层真实交换链，则在真实呈现边界上将叠加层合成到每一帧（真实帧与插帧），消除帧生成时的 UI 闪烁。
    // Classify swap-chain roles: the application boundary prepares input and records GPU commands; when frame generation exposes a distinct real swap chain, composite the overlay at its present boundary onto real and generated frames.
    const auto swapChainIdentity = CanonicalComIdentityToken(swapChain);
    timing.gameWindow = g_presentHookDepth == 1;
    if (g_observeOnly.load(std::memory_order_acquire)) {
        if (g_presentHookDepth == 1) RecordApplicationFrame(swapChainIdentity, gameWindow);
        return;
    }
    std::uintptr_t pairedAppIdentity = 0;
    bool isNativePostFgSwapChain = false;
    bool matchedAppIsXefgProxy = false;
    bool matchedSameDeviceForPreFg = false;
    std::uint64_t restoreRevision = 0;
    std::uint64_t revision = 0;
    std::uintptr_t pairedNativeIdentity = 0;
    {
        RetiredNativePair previousPair;
        std::unique_lock captureLock(g_capturedD3D12QueueMutex, std::try_to_lock);
        if (!captureLock) { timing.busy = true; return; }
        bool hasWindowCapture = false;
        bool matchedAppChain = false;
        for (auto& capture : g_capturedD3D12Queues) {
            if (swapChainIdentity && (swapChainIdentity == capture.appSwapChainIdentity ||
                                      swapChainIdentity == capture.nativeSwapChainIdentity)) {
                if (capture.replacing) return;
                const auto& view = swapChainIdentity == capture.appSwapChainIdentity
                    ? capture.appWatch : capture.nativeWatch;
                if (!view.chain) restoreRevision = g_captureRevision.load(std::memory_order_acquire);
            }
            if (capture.nativeSwapChainIdentity != 0 &&
                capture.nativeSwapChainIdentity == swapChainIdentity &&
                capture.appSwapChainIdentity != swapChainIdentity) {
                isNativePostFgSwapChain = true;
                pairedAppIdentity = capture.appSwapChainIdentity;
                if (!capture.nativeCommandQueue && !capture.nativeResize.observed) return;
                capture.activity.Native(GetTickCount64());
                break;
            }
            // 若外层帧生成代理转发了 QI(IUnknown) 导致应用链与中间代理身份重合，则在此处把实际触发嵌套 Present 的底层真实交换链自动配对为原生链
            // When an outer FG proxy delegates QI(IUnknown) so the app chain shares identity with an intermediate wrapper, auto-pair the distinct underlying swap chain that actually receives the nested Present
            if (g_presentHookDepth >= 2 &&
                g_outerPresentSwapChainIdentity != 0 &&
                swapChainIdentity != 0 &&
                swapChainIdentity != g_outerPresentSwapChainIdentity &&
                capture.appSwapChainIdentity == g_outerPresentSwapChainIdentity &&
                !capture.replacing &&
                capture.outputWindow == gameWindow) {
                // 设备相同不代表队列相同。仅接受该内层链创建时记录的队列。
                // Matching devices do not prove queue ownership. Require the inner factory queue.
                const auto observed = g_captureRevision.load(std::memory_order_acquire);
                captureLock.unlock();
                Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
                queue.Attach(FindCreatedSwapChainQueue(swapChainIdentity));
                if (!queue || !QueueMatchesSwapChainDevice(swapChain, queue.Get())) return;
                SwapChainWatch watch;
                watch.AttachViews(swapChain);
                if (!captureLock.try_lock()) return;
                if (observed != g_captureRevision.load(std::memory_order_acquire) || capture.replacing) {
                    captureLock.unlock();
                    return;
                }
                previousPair.Take(capture);
                g_postFgOverlayReady.store(false, std::memory_order_release);
                capture.nativeWatch = std::move(watch);
                capture.nativeSwapChainIdentity = swapChainIdentity;
                capture.nativeCommandQueue = queue.Detach();
                capture.activity.Native(GetTickCount64());
                capture.sameDeviceForPreFg = !capture.isXefgProxy && capture.appWatch.chain &&
                    QueueMatchesSwapChainDevice(capture.appWatch.chain.Get(), capture.nativeCommandQueue);
                g_captureRevision.fetch_add(1, std::memory_order_release);
                isNativePostFgSwapChain = true;
                pairedAppIdentity = capture.appSwapChainIdentity;
                break;
            }
            if (capture.outputWindow == gameWindow && capture.appSwapChainIdentity != 0) {
                hasWindowCapture = true;
                if (capture.appSwapChainIdentity == swapChainIdentity) {
                    matchedAppChain = true;
                    matchedAppIsXefgProxy = capture.isXefgProxy;
                    matchedSameDeviceForPreFg = capture.sameDeviceForPreFg;
                    if (capture.nativeWatch.chain &&
                        capture.nativeSwapChainIdentity != 0 &&
                        capture.nativeSwapChainIdentity != capture.appSwapChainIdentity &&
                        (capture.nativeResize.observed ? capture.nativeResize.count != 0
                                                       : capture.nativeCommandQueue != nullptr)) {
                        pairedNativeIdentity = capture.nativeSwapChainIdentity;
                    }
                }
            }
        }
        if (!isNativePostFgSwapChain && hasWindowCapture && !matchedAppChain) return;
        revision = g_captureRevision.load(std::memory_order_acquire);
    }
    if (isNativePostFgSwapChain && restoreRevision) RestoreWatch(swapChain, swapChainIdentity, restoreRevision);

    // 帧生成底层真实交换链呈现路径：只做轻量 D3D12 纹理合成，不运行 g_prepareCb、模组回调或帧率统计
    // Frame-generation underlying real swap-chain present path: lightweight D3D12 texture composite only, never running g_prepareCb, mod callbacks or frame stats
    if (isNativePostFgSwapChain) {
        timing.native = true;
        timing.gameWindow = true;
        static std::atomic<bool> s_loggedNativePresentEntry{false};
        if (!s_loggedNativePresentEntry.exchange(true, std::memory_order_acq_rel)) {
            LogInfo("post_fg_native_present_seen=1; swap_chain=0x%llx; app=0x%llx",
                    static_cast<unsigned long long>(swapChainIdentity),
                    static_cast<unsigned long long>(pairedAppIdentity));
        }
        // 最小化期间游戏仍在低频 Present，必须继续合成叠加层，避免恢复窗口时 DWM 先显示出无菜单的裸缓冲而闪烁
        // The game still presents at a low rate while minimized; keep compositing so DWM never restores a bare back buffer without the overlay and flickers
        if (!HasDrawableSwapChainHooks(
                g_dxgiSwapChainHookStatusMask.load(std::memory_order_acquire))) {
            return;
        }
        if (!g_postFgOverlayReady.load(std::memory_order_acquire)) return;
        std::unique_lock lock(g_overlayRenderMutex, std::try_to_lock);
        if (!lock) { timing.busy = true; return; }
        if (revision != g_captureRevision.load(std::memory_order_acquire)) return;
        PublishBackendOnExit publish;
        if (g_resizeInProgress.load(std::memory_order_acquire) != 0) return;
        ApplyPendingColor(swapChainIdentity, pairedAppIdentity);
        if (!RecoverFailedBackend()) return;
        // 即使推迟重绑也不能重放已在插帧前消费的批次。
        // A deferred rebind must never replay a batch consumed before frame generation.
        if (!g_postFgOverlayReady.load(std::memory_order_acquire)) return;
        const auto target = SelectPresentTarget(swapChain, swapChainIdentity);
        if (!target.queue || !target.native) return;
        if (!g_backend.CanSubmitOn(swapChain)) {
            const bool hintValid =
                g_presentColorSpaceHintValid.load(std::memory_order_acquire) != 0 &&
                (g_presentColorSpaceHintIdentity == swapChainIdentity ||
                 (pairedAppIdentity && g_presentColorSpaceHintIdentity == pairedAppIdentity));
            const auto hintCs = static_cast<DXGI_COLOR_SPACE_TYPE>(
                g_presentColorSpaceHint.load(std::memory_order_acquire));
            target.queue->AddRef();
            if (!g_backend.BindD3D12(swapChain, target.queue.Get(), hintCs, hintValid)) {
                return;
            }
        }
        const auto res = g_backend.SubmitPreparedOverlay(target);
        if (res.swapChainChanged || g_backend.IsGpuSubmitFailed()) {
            g_postFgOverlayReady.store(false, std::memory_order_release);
        }
        return;
    }

    RecordApplicationFrame(swapChainIdentity, gameWindow);
    // 准备期间不借用原生链，准备完成后按代次重新确认窗口绑定。
    // Prepare without borrowing the native chain, then verify the binding generation.
    std::unique_lock application(g_prepareCbMutex, std::try_to_lock);
    if (!application) { timing.busy = true; return; }
    const auto prepareStart = timing.enabled ? PresentTiming::Clock::now() : PresentTiming::Clock::time_point{};
    const bool shouldDraw = g_prepareCb && g_prepareCb(gameWindow);
    if (timing.enabled) timing.prepare = PresentTiming::Clock::now() - prepareStart;
    if (!shouldDraw) {
        g_postFgOverlayReady.store(false, std::memory_order_release);
    }
    if (!HasDrawableSwapChainHooks(
            g_dxgiSwapChainHookStatusMask.load(std::memory_order_acquire))) {
        return;
    }

    std::unique_lock lock(g_overlayRenderMutex, std::try_to_lock);
    if (!lock) { timing.busy = true; return; }
    if (g_resizeInProgress.load(std::memory_order_acquire) != 0 ||
        revision != g_captureRevision.load(std::memory_order_acquire)) return;
    PublishBackendOnExit publish;
    if (restoreRevision) RestoreWatch(swapChain, swapChainIdentity, restoreRevision);
    if (!RecoverFailedBackend() || !shouldDraw) return;
    Microsoft::WRL::ComPtr<IDXGISwapChain> pairedNativeSwapChain;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queueOwner;
    ULONGLONG nativePresentTick = 0;
    bool postFgActive = false;
    if (pairedNativeIdentity) {
        std::unique_lock capture(g_capturedD3D12QueueMutex, std::try_to_lock);
        if (!capture) { timing.busy = true; return; }
        if (revision != g_captureRevision.load(std::memory_order_acquire)) return;
        for (auto& entry : g_capturedD3D12Queues) {
            if (entry.replacing || entry.appSwapChainIdentity != swapChainIdentity ||
                entry.nativeSwapChainIdentity != pairedNativeIdentity) continue;
            pairedNativeSwapChain = entry.nativeWatch.chain;
            nativePresentTick = entry.activity.lastNative;
            postFgActive = entry.activity.App(GetTickCount64());
            queueOwner = entry.nativeResize.observed ? entry.nativeResize.buffers[0].Get() : entry.nativeCommandQueue;
            break;
        }
        if (!pairedNativeSwapChain || !queueOwner) return;
    }
    auto* pairedNativeQueue = queueOwner.Get();
    ApplyPendingColor(swapChainIdentity, pairedNativeIdentity);
    if (g_resizeInProgress.load(std::memory_order_acquire) != 0) return;

    const ULONGLONG now = GetTickCount64();
    if (now < g_rendererRetryAfterTick.load(std::memory_order_relaxed)) return;

    // 存在配对原生链时记录激活状态翻转，方便从日志定位 always-on-top 窗口引发的抖动；
    // 首次评估只记录状态不写日志，之后每次翻转限一条
    // Log activation-state flips while a paired native chain exists, so always-on-top-window-induced
    // flapping is diagnosable from the log; the first evaluation only records the state, and each
    // subsequent flip emits one line
    if (pairedNativeSwapChain != nullptr && pairedNativeIdentity != 0) {
        const int state = postFgActive ? 1 : 0;
        const int previous = g_postFgAppChainState.exchange(state, std::memory_order_acq_rel);
        if (previous >= 0 && previous != state) {
            LogInfo("post_fg_app_chain_state=%d; silence_ms=%llu; native_swap_chain=0x%llx",
                    state,
                    static_cast<unsigned long long>(
                        nativePresentTick && now >= nativePresentTick ? now - nativePresentTick : 0),
                    static_cast<unsigned long long>(pairedNativeIdentity));
        }
    }

    // 由宿主全局开关或模组 CRIMSON_OVERLAY_PRE_FG 共同决定是否在插帧前提交渲染；默认开启插帧前，不可用时自动回退到插帧后合成
    // Decide pre-FG submission from the host toggle or any mod's CRIMSON_OVERLAY_PRE_FG; enabled by default and falls back to post-FG compositing when unavailable
    // XeSS-FG 代理链或与配对原生链跨设备时禁止插帧前提交，避免对代理链后台缓冲返回 0x887A002B 或跨设备资源访问
    // Disable pre-FG submission on XeSS-FG proxy chains or across mismatched D3D12 devices to avoid 0x887A002B on proxy back buffers or cross-device resource access
    const bool wantsPreFg =
        postFgActive && matchedSameDeviceForPreFg && g_hasPreFgLayersCb && g_hasPreFgLayersCb();
    if (!wantsPreFg && g_preFgBackend.IsBound()) g_preFgBackend.TryReleaseGpuResourcesWithoutWait();
    if (postFgActive) {
        if (!g_postFgLogged.exchange(true, std::memory_order_acq_rel)) {
            LogInfo("post_fg_compositing=1; app_swap_chain=0x%llx; native_swap_chain=0x%llx",
                    static_cast<unsigned long long>(swapChainIdentity),
                    static_cast<unsigned long long>(pairedNativeIdentity));
        }
        if (!g_backend.CanSubmitOn(pairedNativeSwapChain.Get())) {
            // 仅当旧绑定不是 D3D12 时才整套释放；D3D12 交由 BindD3D12 就地快速 resize，保留管线与图集
            // Only tear down the whole backend when the old binding is not D3D12; D3D12 lets BindD3D12 fast-resize in place and keep pipelines/atlases
            const bool hintValid =
                g_presentColorSpaceHintValid.load(std::memory_order_acquire) != 0 &&
                (g_presentColorSpaceHintIdentity == swapChainIdentity ||
                 g_presentColorSpaceHintIdentity == pairedNativeIdentity);
            const auto hintCs = static_cast<DXGI_COLOR_SPACE_TYPE>(
                g_presentColorSpaceHint.load(std::memory_order_acquire));
            pairedNativeQueue->AddRef();
            if (!g_backend.BindD3D12(pairedNativeSwapChain.Get(), pairedNativeQueue, hintCs, hintValid)) {
                g_postFgOverlayReady.store(false, std::memory_order_release);
                g_rendererRetryAfterTick.store(now + 50, std::memory_order_relaxed);
                return;
            }
        }
        // 录制期间保留 g_postFgOverlayReady 状态（RenderOverlayOnly 失败时会自动保留上一帧批次），避免跨线程原生链在录制间隙跳过合成导致闪烁
        // Preserve g_postFgOverlayReady while recording (RenderOverlayOnly retains the previous batch on failure) so a concurrent native chain never skips compositing mid-record and flickers
        const auto res = g_backend.RenderOverlayOnly(g_selfModule, g_renderCb);
        if (g_backend.IsGpuSubmitFailed()) {
            g_postFgOverlayReady.store(false, std::memory_order_release);
            g_rendererRetryAfterTick.store(now + 50, std::memory_order_relaxed);
            return;
        }
        if (!res.keepOpen) {
            g_postFgOverlayReady.store(false, std::memory_order_release);
            if (g_closeCb) g_closeCb(false);
            return;
        }
        if (res.recreateTarget) {
            g_rendererRetryAfterTick.store(now + 50, std::memory_order_relaxed);
            return;
        }
        if (!res.submitted) return;

        bool preFgHandled = false;
        if (wantsPreFg && now >= g_preFgRetryAfterTick) {
            const auto appTarget = SelectPresentTarget(swapChain, swapChainIdentity);
            const auto& appQueue = appTarget.queue;
            if (!appQueue) {
                if ((g_preFgFallbackLoggedMask.fetch_or(kPreFgFallbackNoAppQueue, std::memory_order_acq_rel) &
                     kPreFgFallbackNoAppQueue) == 0) {
                    LogInfo("pre_fg_overlay_fallback=1; reason=no_app_queue; app_swap_chain=0x%llx",
                            static_cast<unsigned long long>(swapChainIdentity));
                }
            } else if (!g_backend.CanSubmitPreFgOn(swapChain)) {
                if ((g_preFgFallbackLoggedMask.fetch_or(kPreFgFallbackIncompatible, std::memory_order_acq_rel) &
                     kPreFgFallbackIncompatible) == 0) {
                    LogInfo("pre_fg_overlay_fallback=1; reason=incompatible_swap_chain; app_swap_chain=0x%llx",
                            static_cast<unsigned long long>(swapChainIdentity));
                }
            } else {
                const bool isolated = appQueue.Get() != pairedNativeQueue ||
                                      g_backend.GetBoundSwapChain() != swapChain;
                auto& backend = isolated ? g_preFgBackend : g_backend;
                const auto color = static_cast<DXGI_COLOR_SPACE_TYPE>(g_backend.GetBoundColorSpace());
                const bool ready = !isolated || backend.PreparePreFg(swapChain, appQueue.Get(), color);
                if (!isolated && g_preFgBackend.IsBound()) g_preFgBackend.TryReleaseGpuResourcesWithoutWait();
                preFgHandled = ready && backend.SubmitPreparedPreFg(appTarget, g_backend);
                if (!ready || backend.IsGpuSubmitFailed()) g_preFgRetryAfterTick = now + 1000;
                if (preFgHandled) {
                    if (!g_preFgActiveLogged.exchange(true, std::memory_order_acq_rel)) {
                        LogInfo("pre_fg_overlay=1; scope=all; app_swap_chain=0x%llx; native_swap_chain=0x%llx; color_mode=%d; isolated_queue=%d",
                                static_cast<unsigned long long>(swapChainIdentity),
                                static_cast<unsigned long long>(pairedNativeIdentity),
                                backend.GetColorMode(), isolated ? 1 : 0);
                    }
                } else if ((g_preFgFallbackLoggedMask.fetch_or(kPreFgFallbackSubmitFailed, std::memory_order_acq_rel) &
                            kPreFgFallbackSubmitFailed) == 0) {
                    LogWarn("pre_fg_overlay_fallback=1; reason=submit_failed; app_swap_chain=0x%llx",
                            static_cast<unsigned long long>(swapChainIdentity));
                }
            }
        }
        if (g_backend.IsGpuSubmitFailed()) {
            g_postFgOverlayReady.store(false, std::memory_order_release);
            g_rendererRetryAfterTick.store(now + 250, std::memory_order_relaxed);
            return;
        }
        if (!preFgHandled) g_postFgOverlayReady.store(true, std::memory_order_release);
        return;
    }

    g_postFgOverlayReady.store(false, std::memory_order_release);
    if (!postFgActive && matchedAppIsXefgProxy) {
        // Intel XeSS-FG 代理交换链的后台缓冲受 FG 管线保护：后置合成未就绪时跳过应用链直绘并关闭菜单，避免无画面却锁死游戏输入
        // Intel XeSS-FG proxy back buffers are protected by the FG pipeline: skip app-chain direct submit and close the menu while post-FG is inactive so input is not locked invisibly
        if (g_closeCb) g_closeCb(false);
        static std::atomic<bool> s_loggedXefgAppSkip{false};
        if (!s_loggedXefgAppSkip.exchange(true, std::memory_order_acq_rel)) {
            LogWarn("xefg_app_chain_submit_skipped=1; app=0x%llx; reason=post_fg_inactive",
                    static_cast<unsigned long long>(swapChainIdentity));
        }
        return;
    }
    const auto target = SelectPresentTarget(swapChain, swapChainIdentity);
    if (!target.chain) return;
    auto* frameQueue = target.queue.Get();
    if (target.revision && !frameQueue) {
        // 无有效映射时释放菜单输入，不能使用旧队列。
        // A known chain lost its queue mapping. Release menu input instead of using a stale queue.
        if (g_closeCb) g_closeCb(true);
        return;
    }
    if (!frameQueue && g_backend.IsD3D12() && g_backend.CanSubmitOn(swapChain)) return;

    if (!g_backend.CanSubmitOn(swapChain)) {
        const bool hintValid =
            g_presentColorSpaceHintValid.load(std::memory_order_acquire) != 0 &&
            g_presentColorSpaceHintIdentity == swapChainIdentity;
        const auto hintCs = static_cast<DXGI_COLOR_SPACE_TYPE>(
            g_presentColorSpaceHint.load(std::memory_order_acquire));

        bool bound = false;
        if (frameQueue) {
            frameQueue->AddRef();
            bound = g_backend.BindD3D12(swapChain, frameQueue, hintCs,
                                        hintValid);
        } else {
            bound = g_backend.BindD3D11(swapChain, hintCs, hintValid);
        }
        if (!bound) {
            g_rendererRetryAfterTick.store(now + 50,
                                           std::memory_order_relaxed);
            return;
        }
    }

    const auto res = g_backend.RenderAndSubmit(target, g_selfModule, g_renderCb);

    if (g_backend.IsGpuSubmitFailed()) {
        g_rendererRetryAfterTick.store(now + 250, std::memory_order_relaxed);
    } else if (res.swapChainChanged) {
        return;
    } else if (!res.keepOpen && g_closeCb) {
        g_closeCb(false);
// 渲染目标被重建：冷却 250ms 后重试绑定
// Render target was recreated: cool down 250ms before rebinding
    } else if (res.recreateTarget) {
        g_rendererRetryAfterTick.store(now + 250, std::memory_order_relaxed);
    }
}

// ===== SwapChain 钩子回调（对齐 CrimsonRoute） =====
// ===== SwapChain hook callbacks (aligned with CrimsonRoute) =====
// 两种 Present 入口共用渲染流程，保留每个钩子槽的原函数与异常安全重入复位。
// Share rendering between Present entries while retaining each hook slot's original function and exception-safe reentry reset.
template <typename Fn, typename SwapChain, typename... Extra>
HRESULT CallPresentWithOverlay(Fn original, SwapChain* swapChain, UINT syncInterval, UINT flags, Extra... extra) {
    g_presentEntryCount.fetch_add(1, std::memory_order_relaxed);
    if (g_recordingOverlay) return original ? original(swapChain, syncInterval, flags, extra...) : E_FAIL;
    const auto identity = swapChain ? CanonicalComIdentityToken(swapChain) : 0;
    if (g_presentHookDepth >= 1 && identity != 0 && identity != g_activePresentSwapChainIdentity) {
        static std::atomic<bool> s_loggedNestedPresent{false};
        if (!s_loggedNestedPresent.exchange(true, std::memory_order_acq_rel)) {
            LogInfo("nested_present_entered=1; depth=%u; inner=0x%llx; outer=0x%llx; flags=0x%x",
                    g_presentHookDepth,
                    static_cast<unsigned long long>(identity),
                    static_cast<unsigned long long>(g_activePresentSwapChainIdentity),
                    flags);
        }
    }
    if (g_presentHookDepth >= 4 ||
        (identity != 0 && identity == g_activePresentSwapChainIdentity)) {
        return original ? original(swapChain, syncInterval, flags, extra...) : E_FAIL;
    }
    const auto previousIdentity = g_activePresentSwapChainIdentity;
    const auto previousOuterIdentity = g_outerPresentSwapChainIdentity;
    g_outerPresentSwapChainIdentity = previousIdentity;
    g_activePresentSwapChainIdentity = identity;
    ++g_presentHookDepth;
    struct ResetPresent {
        std::uintptr_t prev;
        std::uintptr_t prevOuter;
        ~ResetPresent() {
            --g_presentHookDepth;
            g_activePresentSwapChainIdentity = prev;
            g_outerPresentSwapChainIdentity = prevOuter;
        }
    } resetPresent{previousIdentity, previousOuterIdentity};
    PresentTiming timing;
    if ((flags & DXGI_PRESENT_TEST) == 0) {
        // 录制期间禁止递归取锁。进入原始 Present 前恢复，允许底层交换链正常合成。
        // Prevent recursive lock acquisition while recording. Allow native composition inside the original Present.
        RecordingScope recording;
        try {
            RenderPresentOverlay(swapChain, flags, timing);
            (void)InstallRealSwapChainHooks(swapChain, false);
        } catch (...) {
            g_postFgOverlayReady.store(false, std::memory_order_release);
        }
    }
    if (!timing.enabled || !timing.gameWindow)
        return original ? original(swapChain, syncInterval, flags, extra...) : E_FAIL;
    const auto forwarded = PresentTiming::Clock::now();
    const HRESULT result = original ? original(swapChain, syncInterval, flags, extra...) : E_FAIL;
    try { timing.Finish(forwarded, syncInterval, flags, result); } catch (...) {}
    return result;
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

// 只记录成功请求，在下一次匹配的呈现中更新颜色状态。
// Record successful requests and update color state on the next matching present.
HRESULT STDMETHODCALLTYPE SetColorSpace1Hook(DxgiSetColorSpaceFn original,
    IDXGISwapChain3* swapChain, DXGI_COLOR_SPACE_TYPE colorSpace) {
    ScopedRuntimeHookCall hookCall;
    const HRESULT result = original ? original(swapChain, colorSpace) : E_FAIL;
    if (swapChain && SUCCEEDED(result)) {
        if (GetSwapChainWindow(swapChain) != g_overlayGameWindow.load(std::memory_order_acquire)) return result;
        const auto identity = CanonicalComIdentityToken(swapChain);
        if (!identity) return result;
        std::lock_guard lock(g_colorUpdateMutex);
        g_pendingColorChain = identity;
        g_pendingColor = colorSpace;
        g_colorUpdatePending.store(true, std::memory_order_release);
    }
    return result;
}

// 禁止新提交，等已进入的录制释放后台缓冲。原始调用独占返回值。
// Gate new submissions and drain CPU back-buffer owners. Only DXGI decides the result.
bool BeginPresentResize(IDXGISwapChain* swapChain) {
    const HWND gameWindow = g_overlayGameWindow.load(std::memory_order_acquire);
    if (!swapChain || !gameWindow || g_observeOnly.load(std::memory_order_acquire) ||
        (g_dxgiSwapChainHookStatusMask.load(std::memory_order_acquire) &
         (kSwapChainResizeHook | kSwapChainResize1Hook)) == 0 ||
        !IsRuntimeHooksActive() ||
        GetSwapChainWindow(swapChain) != gameWindow) {
        return false;
    }
    g_resizeInProgress.fetch_add(1, std::memory_order_acq_rel);
    g_postFgOverlayReady.store(false, std::memory_order_release);
    g_captureRevision.fetch_add(1, std::memory_order_acq_rel);
    if (!g_recordingOverlay) {
        RecordingScope recording;
        std::lock_guard lock(g_overlayRenderMutex);
        PublishBackendOnExit publish;
        if (g_preFgBackend.GetBoundSwapChain() == swapChain)
            g_preFgBackend.BeforeResize(swapChain);
        else if (g_backend.GetBoundWindow() == gameWindow)
            g_backend.BeforeResize(swapChain);
    }
    return true;
}

// ResizeBuffers1 成功后捕获逐缓冲 present 队列：逐个 QI 为 ID3D12CommandQueue、解包 Streamline、校验 DIRECT 类型与设备匹配
// After ResizeBuffers1 succeeds, capture the per-back-buffer present queues: QI each to ID3D12CommandQueue, unwrap Streamline, verify DIRECT type and device match
void CaptureResizePresentQueues(IDXGISwapChain3* swapChain, UINT bufferCount,
                                IUnknown* const* presentQueues) {
    if (!swapChain) return;
    ResizeQueues next;
    next.observed = true;
    bool valid = presentQueues && bufferCount && bufferCount <= next.buffers.size();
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
        next.buffers[index].Attach(queue);
    }
    if (valid) next.count = bufferCount;
    else next.buffers = {};
    if (StoreResizePresentQueues(CanonicalComIdentityToken(swapChain), std::move(next))) {
        LogInfo("resize_buffers1_present_queues=%s; requested_count=%u; captured_count=%u; skip_submit=%d",
                valid ? "updated" : "unusable", bufferCount, valid ? bufferCount : 0u, valid ? 0 : 1);
    }
}

void ResetResizePresentQueues(IDXGISwapChain* swapChain) {
    if (swapChain) StoreResizePresentQueues(CanonicalComIdentityToken(swapChain), {});
}

struct ResizeScope {
    explicit ResizeScope(IDXGISwapChain* chain) : tracked(BeginPresentResize(chain)) {}
    ~ResizeScope() { if (tracked) g_resizeInProgress.fetch_sub(1, std::memory_order_acq_rel); }
    ResizeScope(const ResizeScope&) = delete;
    ResizeScope& operator=(const ResizeScope&) = delete;
    const bool tracked;
};

HRESULT STDMETHODCALLTYPE ResizeBuffersHook(DxgiResizeBuffersFn original, IDXGISwapChain* swapChain,
                                            UINT bufferCount, UINT width,
                                            UINT height, DXGI_FORMAT format,
                                            UINT flags) {
    ScopedRuntimeHookCall hookCall;
    ResizeScope resize(swapChain);
    const HRESULT result =
        original ? original(swapChain, bufferCount, width, height, format, flags)
                 : E_FAIL;
    if (resize.tracked && SUCCEEDED(result)) ResetResizePresentQueues(swapChain);
    return result;
}

// IDXGISwapChain3::ResizeBuffers1 钩子：成功时额外捕获逐缓冲 present 队列
// IDXGISwapChain3::ResizeBuffers1 hook: on success also capture the per-back-buffer present queues
HRESULT STDMETHODCALLTYPE ResizeBuffers1Hook(DxgiResizeBuffers1Fn original,
    IDXGISwapChain3* swapChain, UINT bufferCount, UINT width, UINT height,
    DXGI_FORMAT format, UINT flags, const UINT* nodeMasks,
    IUnknown* const* presentQueues) {
    ScopedRuntimeHookCall hookCall;
    ResizeScope resize(swapChain);
    const HRESULT result = original
        ? original(swapChain, bufferCount, width, height, format, flags,
                   nodeMasks, presentQueues)
        : E_FAIL;
    if (resize.tracked && SUCCEEDED(result)) CaptureResizePresentQueues(swapChain, bufferCount, presentQueues);
    return result;
}

// ===== SwapChain vtable 钩子的部分发布与补装 =====
// ===== Partial publication and retry of SwapChain vtable hooks =====
// 每个入槽独立安装并发布，允许暂时只取得 Present 或 Resize 之一；后续捕获和呈现会补齐缺失入口
// Install and publish each entry independently so Present or Resize may become available first; later captures and presents retry missing entries
using PresentHooks = MethodHookPool<DxgiPresentFn, &PresentHook>;
using Present1Hooks = MethodHookPool<DxgiPresent1Fn, &Present1Hook>;
using ResizeHooks = MethodHookPool<DxgiResizeBuffersFn, &ResizeBuffersHook>;
using Resize1Hooks = MethodHookPool<DxgiResizeBuffers1Fn, &ResizeBuffers1Hook>;
using ColorHooks = MethodHookPool<DxgiSetColorSpaceFn, &SetColorSpace1Hook>;

bool PublishSwapChainHook(IDXGISwapChain* swapChain,
                          std::uint32_t hookBits,
                          std::uint32_t replacedBits) {
    if (!swapChain || hookBits == 0 || !IsRuntimeHooksActive()) {
        return false;
    }
    const std::uint32_t mask =
        g_dxgiSwapChainHookStatusMask.fetch_and(~replacedBits,
                                                std::memory_order_acq_rel);
    g_dxgiSwapChainHookStatusMask.fetch_or(hookBits, std::memory_order_acq_rel);
    const std::uint32_t publishedMask = (mask & ~replacedBits) | hookBits;
    if ((mask & hookBits) == hookBits) return true;
    LogInfo("swap_chain_hook_owner=1; mask=0x%x", publishedMask);
    if (!HasDrawableSwapChainHooks(mask) &&
        HasDrawableSwapChainHooks(publishedMask)) {
        LogInfo("swap_chain_hooks_available=1; mask=0x%x", publishedMask);
    }
    return true;
}

// 只读已持有的接口，不在捕获锁内调用代理或安装钩子。
// Sample the referenced views without calling the proxy or installing hooks under the capture lock.
SwapChainHookSlots ReadSwapChainHookSlots(const SwapChainWatch& watch) {
    auto* v1 = watch.separate1 ? watch.separate1.Get() : watch.chain.Get();
    auto* v3 = watch.separate3 ? watch.separate3.Get() : watch.chain.Get();
    return {ReadVtableSlot(watch.chain.Get(), 8),
            ReadVtableSlot(watch.chain.Get(), 13),
            watch.has1 ? ReadVtableSlot(v1, 22) : nullptr,
            watch.has3 ? ReadVtableSlot(v3, 39) : nullptr,
            watch.has3 ? ReadVtableSlot(v3, 38) : nullptr};
}

using HookSnapshots = std::array<HookSnapshot, kMaxCapturedQueues * 2>;

HookSnapshots SnapshotSwapChainHooks() {
    HookSnapshots result{};
    RetiredCaptures expired;
    std::unique_lock lock(g_capturedD3D12QueueMutex, std::try_to_lock);
    if (!lock) return result;
    for (auto& capture : g_capturedD3D12Queues) {
        if (capture.outputWindow && !IsWindow(capture.outputWindow))
            expired.Take(capture);
    }
    const auto revision = g_captureRevision.load(std::memory_order_acquire);
    std::size_t count = 0;
    const auto sample = [&](const SwapChainWatch& watch, std::uintptr_t identity) {
        if (!watch.chain) return;
        auto& item = result[count++];
        item.key = watch.chain.Get();
        item.identity = identity;
        item.revision = revision;
        std::memcpy(&item.table, item.key, sizeof(item.table));
        item.slots = ReadSwapChainHookSlots(watch);
    };
    for (const auto& capture : g_capturedD3D12Queues) {
        sample(capture.appWatch, capture.appSwapChainIdentity);
        sample(capture.nativeWatch, capture.nativeSwapChainIdentity);
    }
    return result;
}

// 槽位目标已读取时的安装核心：给每个目标补装内联钩子并发布状态（调用方持有 g_gameSwapChainHookMutex）
// Installation core with slot targets already read: installs inline hooks on each target and publishes state (caller holds g_gameSwapChainHookMutex)
bool InstallRealSwapChainHooksLocked(IDXGISwapChain* swapChain, const void* table,
                                      const SwapChainHookSlots& slots) {
    // Present1 与 Present 共用实现时同一目标只能安装一种调用约定，共址时安装四参数 Present1 跳板统一接管。
    // When Present1 and Present share an implementation, one target can hold only one calling convention; on a shared address the four-argument Present1 detour takes over both entries.
    const bool present1Shared = slots.present1 && slots.present1 == slots.present;
    std::uint32_t installedBits = 0;
    std::uint32_t replacedBits = 0;
    if (present1Shared) {
        // 共址时必须装四参数跳板：它原样转发 R9。
        // On a shared address the four-argument detour is mandatory: it forwards R9 verbatim.
        // 三参数 Present 调用多出的 R9 会被原函数忽略，四参数 Present1 调用则不会丢失 pPresentParameters。
        // A three-argument Present call's extra R9 is ignored by the original, while a four-argument Present1 call keeps pPresentParameters.
        // 反之三参数跳板会吞掉四参数调用的 R9，属于 ABI 未定义行为。
        // A three-argument detour would instead swallow R9, which is undefined behavior at the ABI level.
        if (Present1Hooks::Install(const_cast<void*>(slots.present1))) {
            installedBits |= kSwapChainPresentHook | kSwapChainPresent1Hook;
            replacedBits |= kSwapChainPresent1Hook;
        }
    } else if (PresentHooks::Install(const_cast<void*>(slots.present))) {
        installedBits |= kSwapChainPresentHook;
    }
    const bool observe = g_observeOnly.load(std::memory_order_acquire);
    if (!observe && ResizeHooks::Install(const_cast<void*>(slots.resize))) {
        installedBits |= kSwapChainResizeHook;
    }
    if (!present1Shared && slots.present1 &&
        Present1Hooks::Install(const_cast<void*>(slots.present1))) {
        // Present1 可用时使用其完整参数签名，并移除 Present 入口为同一实现预留的共用标记。
        // When Present1 is available, use its complete signature and remove the shared marker reserved by Present.
        installedBits |= kSwapChainPresent1Hook;
        replacedBits |= kSwapChainPresentHook;
    }
    if (!observe && slots.resize1 && Resize1Hooks::Install(const_cast<void*>(slots.resize1))) {
        installedBits |= kSwapChainResize1Hook;
    }
    if (!observe && slots.color && ColorHooks::Install(const_cast<void*>(slots.color))) {
        installedBits |= kSwapChainColorHook;
    }
    const std::uint32_t finalMask = installedBits;
    (void)PublishSwapChainHook(swapChain, finalMask, replacedBits);
    const bool ready = observe ? (finalMask & (kSwapChainPresentHook | kSwapChainPresent1Hook)) != 0
                               : HasDrawableSwapChainHooks(finalMask);
    g_chainHooks.Record(swapChain, table, ready,
                        GetTickCount64(), slots);
    return ready;
}

bool InstallRealSwapChainHooks(IDXGISwapChain* swapChain, bool forceRetry) {
    if (!swapChain || !IsRuntimeHooksActive()) return false;
    std::unique_lock lock(g_gameSwapChainHookMutex, std::defer_lock);
    if (forceRetry) lock.lock();
    else if (!lock.try_lock()) return false;
    if (!IsRuntimeHooksActive()) return false;
    const void* table = nullptr;
    std::memcpy(&table, swapChain, sizeof(table));
    if (!forceRetry) {
        if (auto* known = g_chainHooks.Find(swapChain, table)) {
            if (known->drawable || GetTickCount64() < known->retryAfter) return known->drawable;
        }
    }
    SwapChainWatch watch;
    watch.AttachViews(swapChain);
    return InstallRealSwapChainHooksLocked(swapChain, table, ReadSwapChainHookSlots(watch));
}

// Present 类槽位的目标可能由 Present 池或 Present1 池持有（共址时统一由四参数池接管），诊断时两边都要查询
// A present-slot target may be held by either the Present pool or the Present1 pool (on a shared address the four-argument pool takes over), so diagnostics must query both
bool AnyPresentPoolHooksTarget(const void* target) {
    return PresentHooks::HooksTarget(target) || Present1Hooks::HooksTarget(target);
}

// 判断目标入口是否仍跳转到两个 Present 池中任意一个的跳板
// Whether the target entry still jumps to a detour of either Present pool
bool AnyPresentPoolOwnsEntryJump(const void* target) {
    return PresentHooks::OwnsEntryJump(target) || Present1Hooks::OwnsEntryJump(target);
}

// 入口诊断：Present 入口计数停滞且槽位未变时，检查我们的补丁是否仍在函数入口；只记录日志，绝不重新改写第三方占据的入口（避免 Hook 抢夺导致游戏崩溃）
// Entry diagnostics: when the Present entry counter stalls with unchanged slots, check whether our patch is still at the function entry; log only, never rewrite entries occupied by third parties (avoids hook fights that can crash the game)
void DiagnoseSwapChainHookEntry(const SwapChainHookSlots& slots) {
    struct EntryCheck {
        const void* target;
        bool hooked;
        bool owns;
        const char* slot;
    };
    const EntryCheck checks[] = {
        {slots.present, AnyPresentPoolHooksTarget(slots.present),
         AnyPresentPoolOwnsEntryJump(slots.present), "present"},
        {slots.present1, AnyPresentPoolHooksTarget(slots.present1),
         AnyPresentPoolOwnsEntryJump(slots.present1), "present1"},
    };
    for (const auto& check : checks) {
        if (!check.target || !check.hooked || check.owns) continue;
        const ULONGLONG now = GetTickCount64();
        if (now < g_swapChainEntryLogTick.load(std::memory_order_relaxed)) return;
        g_swapChainEntryLogTick.store(now + 10000, std::memory_order_relaxed);
        // 解码入口跳转并穿透无模块中继，记录当前占据入口的模块名，地址打码
        // Decode the entry jump (piercing unowned relays) and record the module currently occupying the entry, with the address redacted
        FunctionEntryDetour detour{};
        const bool jumped = DecodeFunctionEntryDetour(
            static_cast<const std::uint8_t*>(check.target), &detour);
        const void* resolvedTarget =
            jumped ? ResolveFunctionEntryDetourTarget(check.target) : check.target;
        char entryModule[64] = "n/a";
        HookModuleNameForAddress(resolvedTarget,
                                 entryModule, sizeof(entryModule));
        LogWarn("swap_chain_hook_entry_foreign=1; slot=%s; entry_module=%s; "
                "entry_jumped=%d; action=diagnose_only; target_location_redacted=1",
                check.slot, entryModule, jumped ? 1 : 0);
    }
}

// 后台校验单条交换链：槽位目标变化时给新目标增量补装内联钩子（不移除任何第三方钩子）；槽位未变但 Present 入口计数不增长时只做入口诊断
// Background verification of one swap chain: additively reinstalls inline hooks on new slot targets (never removing third-party hooks); runs entry diagnostics only when slots are unchanged but the Present entry counter stalls
bool VerifyWatchedSwapChainHook(const HookSnapshot& sample, bool presentProgressing) {
    const auto& [swapChain, identity, table, slots, revision] = sample;
    if (!swapChain || !IsRuntimeHooksActive()) return false;
    std::unique_lock lock(g_gameSwapChainHookMutex, std::try_to_lock);
    if (!lock.owns_lock() || !IsRuntimeHooksActive() ||
        revision != g_captureRevision.load(std::memory_order_acquire)) return false;
    const ULONGLONG now = GetTickCount64();
    // 精确命中：虚表与槽位都与记录一致
    // Exact hit: both the vtable and the slots match the record
    if (auto* known = g_chainHooks.Find(swapChain, table)) {
        if (known->drawable && known->slots == slots) {
            if (!presentProgressing) DiagnoseSwapChainHookEntry(slots);
            return true;
        }
        if (!known->drawable && now < known->retryAfter) return false;
    }
    // 换表但槽位目标不变：内联钩子挂在函数地址上，换表不影响钩子生效，仅静默刷新记录
    // Table swapped but slot targets unchanged: inline hooks live on function addresses, so a table swap does not affect them; refresh the record silently
    for (const auto& entry : g_chainHooks.entries) {
        if (entry.chain == swapChain && entry.drawable && entry.slots == slots) {
            g_chainHooks.Record(swapChain, table, true, now, slots);
            return true;
        }
    }
    // 槽位目标真正变化（帧生成代理替换虚表或改写槽位）：给新目标增量补装
    // Slot targets genuinely changed (frame-generation proxy swapped the vtable or rewired slots): additively install on the new targets
    const bool rebound = InstallRealSwapChainHooksLocked(swapChain, table, slots);
    if (now >= g_swapChainRebindLogTick.load(std::memory_order_relaxed)) {
        g_swapChainRebindLogTick.store(now + 5000, std::memory_order_relaxed);
        char presentModule[64] = "n/a";
        char present1Module[64] = "n/a";
        HookModuleNameForAddress(slots.present, presentModule, sizeof(presentModule));
        HookModuleNameForAddress(slots.present1, present1Module, sizeof(present1Module));
        LogInfo("swap_chain_hook_rebind=1; drawable=%d; present_module=%s; "
                "present1_module=%s; target_location_redacted=1",
                rebound ? 1 : 0, presentModule, present1Module);
    }
    return rebound;
}

// 输出单条交换链的钩子完整性快照：虚表是否换过、槽位目标模块、我们的钩子是否仍挂在目标上、函数入口是否仍跳到我们的跳板，以及冲突者模块名；函数地址打码，只记模块名
// Log a hook-integrity snapshot for one swap chain: whether the vtable was swapped, slot target modules, whether our hooks still sit on the targets, whether entries still jump to our detours, and the conflicter module name; function addresses are redacted, only module names are recorded
void LogSwapChainIntegritySnapshotLine(const HookSnapshot& sample) {
    const auto& [swapChain, identity, table, slots, revision] = sample;
    std::unique_lock lock(g_gameSwapChainHookMutex, std::try_to_lock);
    if (!lock.owns_lock() || revision != g_captureRevision.load(std::memory_order_acquire)) return;
    const auto* known = g_chainHooks.Find(swapChain, table);
    const bool tableIsNew = known == nullptr;
    const bool slotsChanged = known && !(known->slots == slots);
    struct SlotInfo {
        bool hooked = false;
        bool entryOurs = false;
        bool entryJumped = false;
        const char* targetModule = "n/a";
        const char* entryOwnerModule = "none";
        const char* conflicterModule = "-";
    };
    // 汇总一个槽位：目标模块、是否被本池持有、入口跳转归属与冲突者（入口被他人占据且不是我们时即为冲突者）
    // Summarize one slot: target module, whether this pool holds it, entry-jump ownership, and the conflicter (the module occupying the entry when it is not us)
    const auto describe = [](const void* target, bool hookedByPool,
                             bool (*ownsEntry)(const void*), char* targetModule,
                             std::size_t targetModuleSize, char* entryOwnerModule,
                             std::size_t entryOwnerModuleSize) {
        SlotInfo info;
        info.hooked = hookedByPool;
        if (!target) return info;
        HookModuleNameForAddress(target, targetModule, targetModuleSize);
        info.targetModule = targetModule;
        FunctionEntryDetour detour{};
        if (DecodeFunctionEntryDetour(
                static_cast<const std::uint8_t*>(target), &detour)) {
            info.entryJumped = true;
            const void* resolvedTarget = ResolveFunctionEntryDetourTarget(target);
            HookModuleNameForAddress(resolvedTarget, entryOwnerModule,
                                     entryOwnerModuleSize);
            info.entryOwnerModule = entryOwnerModule;
            if (hookedByPool) info.entryOurs = ownsEntry(target);
            // 入口跳转到他人模块且不是我们的跳板：该模块就是冲突者
            // Entry jumps to another module and not to our detour: that module is the conflicter
            if (!info.entryOurs) info.conflicterModule = entryOwnerModule;
        }
        return info;
    };
    char presentTargetModule[64] = "n/a";
    char present1TargetModule[64] = "n/a";
    char presentEntryOwner[64] = "none";
    char present1EntryOwner[64] = "none";
    const SlotInfo present = describe(slots.present,
                                      AnyPresentPoolHooksTarget(slots.present),
                                      &AnyPresentPoolOwnsEntryJump,
                                      presentTargetModule, sizeof(presentTargetModule),
                                      presentEntryOwner, sizeof(presentEntryOwner));
    const SlotInfo present1 = describe(slots.present1,
                                       AnyPresentPoolHooksTarget(slots.present1),
                                       &AnyPresentPoolOwnsEntryJump,
                                       present1TargetModule, sizeof(present1TargetModule),
                                       present1EntryOwner, sizeof(present1EntryOwner));
    LogInfo("swap_chain_integrity=1; chain=0x%llx; table_is_new=%d; slots_changed=%d; "
            "present_target_module=%s; present_hooked=%d; present_entry_ours=%d; "
            "present_entry_owner=%s; present_conflicter=%s; "
            "present1_target_module=%s; present1_hooked=%d; present1_entry_ours=%d; "
            "present1_entry_owner=%s; present1_conflicter=%s; "
            "present_entries=%llu; target_location_redacted=1",
            static_cast<unsigned long long>(identity), tableIsNew ? 1 : 0,
            slotsChanged ? 1 : 0, present.targetModule, present.hooked ? 1 : 0,
            present.entryOurs ? 1 : 0, present.entryOwnerModule,
            present.conflicterModule, present1.targetModule, present1.hooked ? 1 : 0,
            present1.entryOurs ? 1 : 0, present1.entryOwnerModule,
            present1.conflicterModule,
            static_cast<unsigned long long>(
                g_presentEntryCount.load(std::memory_order_relaxed)));
}

//输出全部观察链的完整性快照（供停滞诊断与 prepare_callback_absent 告警使用）
// Log integrity snapshots for all watched chains (used by stall diagnostics and the prepare_callback_absent warning)
void LogWatchedSwapChainIntegritySnapshot() {
    for (const auto& sample : SnapshotSwapChainHooks()) {
        if (sample.key) LogSwapChainIntegritySnapshotLine(sample);
    }
}

// ===== SwapChain 捕获（严格按 CrimsonRoute 校验 D3D12 DIRECT 队列，防辅助 D3D11 链抢占） =====
// ===== Swap-chain capture (strictly requires a D3D12 DIRECT queue per CrimsonRoute so a helper D3D11 chain cannot hijack) =====
// factory 创建交换链后捕获：设备须能 QI 出与交换链匹配的 D3D12 DIRECT 队列，然后安装 vtable 钩子并写入捕获表
// After the factory creates a swap chain, capture it: the device must QI to a D3D12 DIRECT queue matching the swap chain, then install vtable hooks and register the capture table
bool CapturePresentSwapChain(IUnknown* device, IDXGISwapChain* swapChain,
                             HWND outputWindow,
                             IDXGISwapChain* nestedInternalSwapChain = nullptr,
                             std::uintptr_t nestedInternalIdentity = 0,
                             ID3D12CommandQueue* nestedInternalQueue = nullptr,
                             bool isXefgProxy = false) {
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
    std::uintptr_t nativeSwapChainIdentity =
        CanonicalComIdentityToken(nativeSwapChain);
    IDXGISwapChain* effectiveNativeSwapChain = nativeSwapChain;
    ID3D12CommandQueue* effectiveNativeQueue = nullptr;
    if (nestedInternalSwapChain && nestedInternalIdentity != 0 &&
        nestedInternalIdentity != appSwapChainIdentity) {
        effectiveNativeSwapChain = nestedInternalSwapChain;
        nativeSwapChainIdentity = nestedInternalIdentity;
        if (nestedInternalQueue &&
            QueueMatchesSwapChainDevice(nestedInternalSwapChain, nestedInternalQueue)) {
            effectiveNativeQueue = nestedInternalQueue;
            effectiveNativeQueue->AddRef();
        }
    } else if (nativeSwapChain && nativeSwapChainIdentity != 0 &&
               nativeSwapChainIdentity != appSwapChainIdentity) {
        (void)InstallRealSwapChainHooks(nativeSwapChain, true);
        // 仅解包无法确认内部队列。保持应用链提交，直到内部队列来源明确。
        // Unwrapping alone cannot establish ownership. Keep drawing at the application
        // boundary instead of lending its queue to a distinct inner chain.
        LogInfo("present_inner_queue=unverified; fallback=application");
    }
    const bool hooksAvailable = InstallRealSwapChainHooks(hookSwapChain, true);
    const std::uintptr_t hookSwapChainIdentity =
        CanonicalComIdentityToken(hookSwapChain);
    if (!hooksAvailable) {
        queue->Release();
        SafeRelease(&effectiveNativeQueue);
        SafeRelease(&nativeSwapChain);
        return false;
    }

    const HWND captureWindow =
        outputWindow ? outputWindow : GetSwapChainWindow(hookSwapChain);
    if (!captureWindow) {
        // 没有可用输出窗口（ForCoreWindow/ForComposition）：不写入捕获表。
        // No usable output window (ForCoreWindow/ForComposition): skip the capture table.
        // 避免 AttachViews 的 ComPtr 引用长期占用捕获槽，并阻止其他模组销毁重建交换链。
        // This keeps the ComPtr references held by AttachViews from occupying a capture slot or stopping other mods from recreating the chain.
        // 虚表钩子已经安装，呈现路径会因窗口不匹配而安全跳过。
        // The vtable hooks are already installed, and the present path skips safely on the window mismatch.
        queue->Release();
        SafeRelease(&effectiveNativeQueue);
        SafeRelease(&nativeSwapChain);
        LogInfo("present_capture_skipped=1; reason=no_output_window; hooks_installed=1");
        return false;
    }
    SwapChainWatch appWatch, nativeWatch;
    appWatch.AttachViews(hookSwapChain);
    if (effectiveNativeSwapChain && nativeSwapChainIdentity != appSwapChainIdentity)
        nativeWatch.AttachViews(effectiveNativeSwapChain);
    RetiredCaptures retired;
    HWND relatchedFrom = nullptr;
    bool relatched = false;
    {
        std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
        CapturedD3D12Queue* destination = ClaimCapturedD3D12QueueSlotLocked(
            appSwapChainIdentity, nativeSwapChainIdentity,
            hookSwapChainIdentity, captureWindow, retired);
        retired.Take(*destination);
        destination->appWatch = std::move(appWatch);
        destination->nativeWatch = std::move(nativeWatch);
        destination->appSwapChainIdentity = appSwapChainIdentity;
        destination->nativeSwapChainIdentity = nativeSwapChainIdentity;
        destination->hookSwapChainIdentity = hookSwapChainIdentity;
        destination->outputWindow = captureWindow;
        destination->commandQueue = queue;
        destination->nativeCommandQueue = effectiveNativeQueue;
        destination->isXefgProxy = isXefgProxy;
        destination->sameDeviceForPreFg = !isXefgProxy &&
            effectiveNativeQueue != nullptr &&
            QueueMatchesSwapChainDevice(swapChain, effectiveNativeQueue);
        g_postFgOverlayReady.store(false, std::memory_order_release);
        // 首次锁定，或旧窗口已销毁/隐藏时改锁到新捕获的游戏窗口
        // Latch the first time, or re-latch to the newly captured game window when the old one was destroyed or hidden
        relatchedFrom = g_overlayGameWindow.load(std::memory_order_acquire);
        relatched =
            ShouldReplaceOverlayGameWindow(relatchedFrom, captureWindow, true) &&
            g_overlayGameWindow.compare_exchange_strong(
                relatchedFrom, captureWindow, std::memory_order_acq_rel);
    }
    SafeRelease(&nativeSwapChain);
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
// 跟踪同一线程内的 CreateSwapChain 嵌套深度：外层返回给游戏的交换链正常捕获，内层由帧生成代理创建的底层真交换链记录身份与队列并挂接虚表，以便在真实呈现边界上后置合成共享叠加层
// Track per-thread CreateSwapChain nesting depth: capture the outer swap chain returned to the game, while recording the inner real swap chain's identity and queue and hooking its vtable for post-FG compositing
struct ScopedCreateSwapChainDepth {
    bool isOuter = false;
    ScopedCreateSwapChainDepth() noexcept {
        isOuter = (g_createSwapChainDepth == 0);
        ++g_createSwapChainDepth;
        if (isOuter) {
            g_nestedInternalSwapChainIdentity = 0;
            SafeRelease(&g_nestedInternalSwapChain);
            SafeRelease(&g_nestedInternalQueue);
        }
    }
    ~ScopedCreateSwapChainDepth() {
        --g_createSwapChainDepth;
        if (isOuter) {
            g_nestedInternalSwapChainIdentity = 0;
            SafeRelease(&g_nestedInternalSwapChain);
            SafeRelease(&g_nestedInternalQueue);
        }
    }
};

void HandleCreatedSwapChain(const ScopedCreateSwapChainDepth& depth,
                            IUnknown* device, IDXGISwapChain* swapChain,
                            HWND outputWindow) {
    if (!swapChain) return;
    if (g_observeOnly.load(std::memory_order_acquire)) {
        if (depth.isOuter && outputWindow) (void)InstallRealSwapChainHooks(swapChain, true);
        return;
    }
    RecordCreatedSwapChainQueue(swapChain, device);
    if (!depth.isOuter) {
        // 若内层交换链被 Streamline（sl.interposer.dll）包装，解包到底层真实 dxgi.dll 交换链，
        // 确保 pairedNativeIdentity 与实际触发嵌套 Present 的底层交换链一致
        // If the inner swap chain is wrapped by Streamline (sl.interposer.dll), unwrap to the underlying real dxgi.dll swap chain
        // so pairedNativeIdentity matches the chain that actually receives the nested Present call
        IDXGISwapChain* unwrappedInner = TryUnwrapStreamlineNativeInterface(swapChain);
        if (unwrappedInner) RecordCreatedSwapChainQueue(unwrappedInner, device);
        IDXGISwapChain* effectiveInner = unwrappedInner ? unwrappedInner : swapChain;
        const auto innerIdentity = CanonicalComIdentityToken(effectiveInner);
        if (innerIdentity != 0) {
            g_nestedInternalSwapChainIdentity = innerIdentity;
            // 持有内层交换链引用直到外层作用域结束，防止帧生成初始化期间释放临时接口指针导致悬空解引用
            // Hold a reference to the inner swap chain until the outer scope exits so temporary interface releases during FG init cannot leave a dangling pointer
            SafeRelease(&g_nestedInternalSwapChain);
            g_nestedInternalSwapChain = effectiveInner;
            g_nestedInternalSwapChain->AddRef();
            SafeRelease(&g_nestedInternalQueue);
            ID3D12CommandQueue* innerQueue = nullptr;
            if (device && SUCCEEDED(device->QueryInterface(
                    __uuidof(ID3D12CommandQueue),
                    reinterpret_cast<void**>(&innerQueue))) && innerQueue) {
                if (ID3D12CommandQueue* unwrapped = TryUnwrapStreamlineNativeInterface(innerQueue)) {
                    innerQueue->Release();
                    innerQueue = unwrapped;
                }
                if (innerQueue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT &&
                    QueueMatchesSwapChainDevice(effectiveInner, innerQueue)) {
                    g_nestedInternalQueue = innerQueue;
                } else {
                    innerQueue->Release();
                }
            }
            (void)InstallRealSwapChainHooks(swapChain, true);
            if (unwrappedInner) (void)InstallRealSwapChainHooks(unwrappedInner, true);
        }
        SafeRelease(&unwrappedInner);
        return;
    }
    CapturePresentSwapChain(device, swapChain, outputWindow,
                            g_nestedInternalSwapChain,
                            g_nestedInternalSwapChainIdentity,
                            g_nestedInternalQueue);
}

// IDXGIFactory::CreateSwapChain 钩子：原始调用成功后捕获交换链
// IDXGIFactory::CreateSwapChain hook: capture the swap chain after the original call succeeds
HRESULT STDMETHODCALLTYPE CreateSwapChainHook(CreateSwapChainFn original,
    IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* description,
    IDXGISwapChain** swapChain) {
    ScopedRuntimeHookCall hookCall;
    ScopedCreateSwapChainDepth depth;
    const auto ticket = original && description && swapChain && IsRuntimeHooksActive()
        ? BeginWindowReplacement(description->OutputWindow) : 0;
    const HRESULT result = original
        ? original(factory, device, description, swapChain)
        : E_FAIL;
    FinishWindowReplacement(ticket, SUCCEEDED(result) && swapChain && *swapChain);
    if (FAILED(result)) {
        LogWarn("create_swapchain_failed=1; entry=CreateSwapChain; hr=0x%08X; hwnd=0x%p",
                static_cast<unsigned>(result),
                static_cast<void*>(description ? description->OutputWindow : nullptr));
    }
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        HandleCreatedSwapChain(
            depth, device, *swapChain,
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
    ScopedCreateSwapChainDepth depth;
    const auto ticket = original && description && swapChain && IsRuntimeHooksActive()
        ? BeginWindowReplacement(window) : 0;
    const HRESULT result = original
        ? original(factory, device, window, description,
                                           fullscreen, output, swapChain)
        : E_FAIL;
    FinishWindowReplacement(ticket, SUCCEEDED(result) && swapChain && *swapChain);
    if (FAILED(result)) {
        LogWarn("create_swapchain_failed=1; entry=CreateSwapChainForHwnd; hr=0x%08X; hwnd=0x%p",
                static_cast<unsigned>(result), static_cast<void*>(window));
    }
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        HandleCreatedSwapChain(depth, device, *swapChain, window);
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
    ScopedCreateSwapChainDepth depth;
    const HRESULT result = original
        ? original(factory, device, window,
                                                 description, output, swapChain)
        : E_FAIL;
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        HandleCreatedSwapChain(depth, device, *swapChain, nullptr);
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
    ScopedCreateSwapChainDepth depth;
    const HRESULT result = original
        ? original(factory, device, description,
                                                  output, swapChain)
        : E_FAIL;
    if (SUCCEEDED(result) && swapChain && *swapChain) {
        HandleCreatedSwapChain(depth, device, *swapChain, nullptr);
    }
    return result;
}

// factory 创建返回后，按 vtable 槽位安装四个 CreateSwapChain* 钩子（跳过已匹配或被他模块占用的目标）
// After a factory is created, install the four CreateSwapChain* vtable hooks (skipping already-matching or foreign-owned targets)
// 槽位口径：IDXGIFactory 止于 11（10=CreateSwapChain），IDXGIFactory1 止于 13，IDXGIFactory2 止于 17（15=ForHwnd、16=ForCoreWindow、17=ForComposition）
// Slot layout: IDXGIFactory ends at 11 (10=CreateSwapChain), IDXGIFactory1 at 13, and IDXGIFactory2 at 17 (15=ForHwnd, 16=ForCoreWindow, 17=ForComposition)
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
    const bool compositionInstalled = CompositionFactoryHooks::Install(ReadVtableSlot(factory2, 17));

// factory 方法掩码：bit0=CreateSwapChain、bit1=ForHwnd、bit2=ForCoreWindow、bit3=ForComposition
// factory method mask: bit0=CreateSwapChain, bit1=ForHwnd, bit2=ForCoreWindow, bit3=ForComposition
    std::uint32_t installedMask = 0;
    if (legacyInstalled) installedMask |= 0x01u;
    if (hwndInstalled) installedMask |= 0x02u;
    if (coreWindowInstalled) installedMask |= 0x04u;
    if (compositionInstalled) installedMask |= 0x08u;
    g_dxgiFactoryMethodHookStatusMask.fetch_or(
        installedMask, std::memory_order_acq_rel);
    const std::uint32_t publishedMask =
        g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire);

    SafeRelease(&factory2);
    SafeRelease(&factory);
    return publishedMask != 0;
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

// 仅为已知的窗口开始替换，原调用成功后才发布新上下文。
// Replace only a known window and publish a new context only after success.
int __cdecl XefgInitFromSwapChainHook(void* hSwapChain, ID3D12CommandQueue* pCmdQueue, const void* pInitParams) {
    ScopedRuntimeHookCall hookCall;
    const HWND window = ReleaseXefgNestedChain(hSwapChain);
    const auto ticket = BeginWindowReplacement(window);
    const int result = g_originalXefgInitFromSwapChain
        ? g_originalXefgInitFromSwapChain(hSwapChain, pCmdQueue, pInitParams)
        : -1;
    FinishWindowReplacement(ticket, result == 0);
    if (result == 0) StoreXefgContext(hSwapChain, window, pCmdQueue, false);
    LogInfo("xefg_init_from_swapchain=1; handle=0x%llx; queue=0x%llx; result=%d",
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(hSwapChain)),
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pCmdQueue)),
            result);
    return result;
}

int __cdecl XefgInitFromSwapChainDescHook(void* hSwapChain, HWND hWnd,
                                          const DXGI_SWAP_CHAIN_DESC1* pSwapChainDesc,
                                          const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* pFullscreenDesc,
                                          ID3D12CommandQueue* pCmdQueue, IDXGIFactory2* pFactory,
                                          const void* pInitParams) {
    ScopedRuntimeHookCall hookCall;
    ScopedCreateSwapChainDepth depth;
    ReleaseXefgNestedChain(hSwapChain);
    const auto ticket = g_originalXefgInitFromSwapChainDesc && IsRuntimeHooksActive()
        ? BeginWindowReplacement(hWnd) : 0;
    const int result = g_originalXefgInitFromSwapChainDesc
        ? g_originalXefgInitFromSwapChainDesc(hSwapChain, hWnd, pSwapChainDesc, pFullscreenDesc,
                                              pCmdQueue, pFactory, pInitParams)
        : -1;
    FinishWindowReplacement(ticket, result == 0);
    if (result == 0) StoreXefgContext(hSwapChain, hWnd, pCmdQueue, depth.isOuter);
    LogInfo("xefg_init_from_swapchain_desc=1; handle=0x%llx; hwnd=0x%llx; queue=0x%llx; result=%d; has_inner=%d; has_inner_queue=%d; inner=0x%llx",
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(hSwapChain)),
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(hWnd)),
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(pCmdQueue)),
            result,
            (g_nestedInternalSwapChain && g_nestedInternalSwapChainIdentity != 0) ? 1 : 0,
            g_nestedInternalQueue ? 1 : 0,
            static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(g_nestedInternalSwapChain)));
    return result;
}

int __cdecl XefgGetSwapChainPtrHook(void* hSwapChain, REFIID riid, void** ppSwapChain) {
    ScopedRuntimeHookCall hookCall;
    const int result = g_originalXefgGetSwapChainPtr
        ? g_originalXefgGetSwapChainPtr(hSwapChain, riid, ppSwapChain)
        : -1;
    if (result == 0 && ppSwapChain && *ppSwapChain && IsRuntimeHooksActive()) {
        Microsoft::WRL::ComPtr<IDXGISwapChain> proxy;
        auto* unk = static_cast<IUnknown*>(*ppSwapChain);
        if (SUCCEEDED(unk->QueryInterface(IID_PPV_ARGS(&proxy))) && proxy) {
            const auto context = ReadXefgContext(hSwapChain, GetSwapChainWindow(proxy.Get()));
            const bool captured = context.queue
                ? CapturePresentSwapChain(context.queue.Get(), proxy.Get(), context.window,
                                          context.nestedSwapChain.Get(), context.nestedIdentity,
                                          context.nestedQueue.Get(), true)
                : InstallRealSwapChainHooks(proxy.Get(), true);
            LogInfo("xefg_get_swapchain_ptr=1; handle=%p; proxy=%p; has_queue=%d; has_inner=%d; captured=%d",
                    hSwapChain, static_cast<void*>(proxy.Get()), context.queue ? 1 : 0,
                    context.nestedSwapChain ? 1 : 0, captured ? 1 : 0);
        }
    } else if (result != 0) {
        LogWarn("xefg_get_swapchain_ptr_failed=1; handle=0x%llx; result=%d",
                static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(hSwapChain)),
                result);
    }
    return result;
}

int __cdecl XefgDestroyHook(void* hSwapChain) {
    ScopedRuntimeHookCall hookCall;
    const HWND window = ReleaseXefgNestedChain(hSwapChain);
    const auto ticket = BeginWindowReplacement(window);
    const int result = g_originalXefgDestroy ? g_originalXefgDestroy(hSwapChain) : -1;
    if (result == 0) RemoveXefgHandle(hSwapChain);
    FinishWindowReplacement(ticket, result == 0);
    return result;
}

// 安装已加载的 dxgi.dll（及 sl.interposer.dll）的 CreateDXGIFactory* 导出钩子；不在启动期主动调用 CreateDXGIFactory1 或 Streamline 导出，避免抢在 OptiScaler 与 Streamline 初始化前改写工厂虚表
// Install CreateDXGIFactory* export hooks on loaded dxgi.dll (and sl.interposer.dll); do not probe CreateDXGIFactory1 or Streamline exports at startup so we never patch factory vtables ahead of OptiScaler or Streamline
bool InstallDxgiFactoryExportHooks(bool allowDelayedNativeProbe = false) {
    std::lock_guard bootstrapLock(g_bootstrapMutex);
    if (!IsRuntimeHooksActive()) return false;
    if (!g_dxgiRetained) {
        g_dxgiRetained = dxgi::RetainDxgi(true);
        const bool application = g_dxgiRetained != nullptr;
        if (!application) g_dxgiRetained = dxgi::RetainDxgi(false);
        if (g_dxgiRetained) {
            const FARPROC entry = GetProcAddress(g_dxgiRetained, "CreateDXGIFactory1");
            FunctionEntryDetour detour{};
            g_nativeProbeAllowed = !application && entry &&
                !DecodeFunctionEntryDetour(reinterpret_cast<const std::uint8_t*>(entry), &detour);
            LogInfo("dxgi_source=%s; delayed_native_probe=%d",
                    application ? "application" : "system", g_nativeProbeAllowed ? 1 : 0);
        }
    }
    const HMODULE dxgi = g_dxgiRetained;

    const FARPROC create0 = dxgi ? GetProcAddress(dxgi, "CreateDXGIFactory") : nullptr;
    const FARPROC create1 = dxgi ? GetProcAddress(dxgi, "CreateDXGIFactory1") : nullptr;
    const FARPROC create2 = dxgi ? GetProcAddress(dxgi, "CreateDXGIFactory2") : nullptr;

// 导出函数安装：已安装则跳过，否则经 MinHook 安装并保存原函数指针
// Export install: skip if already installed, otherwise install via MinHook and save the original pointer
    const auto install = [](FunctionHook* hook, FARPROC target,
                            void* replacement, PVOID* original) {
        if (!target) return false;
        const auto state = GetFunctionHookTargetState(hook, reinterpret_cast<void*>(target));
        if (state != FunctionHookTargetState::NotInstalled)
            return state == FunctionHookTargetState::Matching;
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
    if (g_streamlineExportHookAttemptModule.exchange(
            streamline, std::memory_order_acq_rel) != streamline) {
        g_streamlineUnavailableLoggedMask.store(0,
                                                std::memory_order_release);
    }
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
    const std::uint32_t unavailableMask =
        (streamline && !GetProcAddress(streamline, "CreateDXGIFactory")
             ? 0x01u
             : 0u) |
        (streamline && !GetProcAddress(streamline, "CreateDXGIFactory1")
             ? 0x02u
             : 0u) |
        (streamline && !GetProcAddress(streamline, "CreateDXGIFactory2")
             ? 0x04u
             : 0u);
    const std::uint32_t loggedMask =
        g_streamlineUnavailableLoggedMask.load(std::memory_order_acquire);
    if (streamline && unavailableMask != 0 &&
        (loggedMask & unavailableMask) != unavailableMask &&
        g_streamlineUnavailableLoggedMask.fetch_or(
            unavailableMask, std::memory_order_acq_rel) == loggedMask) {
        LogWarn("streamline_export_hooks_unavailable=1; "
                "missing_mask=0x%x; retry_same_module=1",
                unavailableMask);
    }

    // 仅在延迟回退阶段且工厂方法仍未被游戏调用捕获时，直接经保存的原函数探测原生 DXGI 工厂（绝不重入外部代理或提前调用 Streamline）
    // Only during the delayed fallback when the game has not yet triggered our export hooks, probe via the saved original DXGI function (never re-entering proxy hooks or calling Streamline early)
    if (allowDelayedNativeProbe && g_nativeProbeAllowed && create1Installed &&
        g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire) == 0 &&
        g_dxgiSwapChainHookStatusMask.load(std::memory_order_acquire) == 0 &&
        g_originalCreateDxgiFactory1) {
        IDXGIFactory2* probeFactory = nullptr;
        const HRESULT probeResult = g_originalCreateDxgiFactory1(
            __uuidof(IDXGIFactory2), reinterpret_cast<void**>(&probeFactory));
        g_dxgiFactoryProbeResult.store(probeResult, std::memory_order_release);
        if (SUCCEEDED(probeResult) && probeFactory) {
            InstallReturnedFactoryHooks(probeFactory);
            probeFactory->Release();
        }
    }

    // 同步挂钩 libxess_fg.dll，确保 XeSS 帧生成代理交换链的 Present/Resize 与初始化引用计数兼容
    // Also hook libxess_fg.dll so XeSS-FG proxy swap chains are hooked and init refcount stays 1
    HMODULE xefg = nullptr;
    if (!g_observeOnly.load(std::memory_order_acquire) &&
        GetModuleHandleExW(0, L"libxess_fg.dll", &xefg) && xefg) {
        if (g_xefgRetained && g_xefgRetained != xefg) {
            FreeLibrary(g_xefgRetained);
            g_xefgRetained = nullptr;
        }
        if (!g_xefgRetained) g_xefgRetained = xefg;
        else FreeLibrary(xefg);

        const ULONGLONG now = GetTickCount64();
        const HMODULE prevAttempt = g_xefgHookAttemptModule.load(std::memory_order_acquire);
        const bool sameModule = prevAttempt == xefg;
        const bool retryDue = now >= g_xefgRetryAfterTick.load(std::memory_order_acquire);
        if (!sameModule || retryDue) {
            g_xefgHookAttemptModule.store(xefg, std::memory_order_release);
            g_xefgRetryAfterTick.store(now + 1000, std::memory_order_release);
            const FARPROC initChain = GetProcAddress(xefg, "xefgSwapChainD3D12InitFromSwapChain");
            const FARPROC initDesc = GetProcAddress(xefg, "xefgSwapChainD3D12InitFromSwapChainDesc");
            const FARPROC getPtr = GetProcAddress(xefg, "xefgSwapChainD3D12GetSwapChainPtr");
            const FARPROC destroyChain = GetProcAddress(xefg, "xefgSwapChainDestroy");
            std::uint32_t xefgMask = 0;
            if (install(&g_xefgInitFromSwapChainHook, initChain,
                        FunctionToPointer(&XefgInitFromSwapChainHook),
                        reinterpret_cast<PVOID*>(&g_originalXefgInitFromSwapChain))) {
                xefgMask |= 0x01u;
            }
            if (install(&g_xefgInitFromSwapChainDescHook, initDesc,
                        FunctionToPointer(&XefgInitFromSwapChainDescHook),
                        reinterpret_cast<PVOID*>(&g_originalXefgInitFromSwapChainDesc))) {
                xefgMask |= 0x02u;
            }
            if (install(&g_xefgGetSwapChainPtrHook, getPtr,
                        FunctionToPointer(&XefgGetSwapChainPtrHook),
                        reinterpret_cast<PVOID*>(&g_originalXefgGetSwapChainPtr))) {
                xefgMask |= 0x04u;
            }
            if (install(&g_xefgDestroyHook, destroyChain,
                        FunctionToPointer(&XefgDestroyHook),
                        reinterpret_cast<PVOID*>(&g_originalXefgDestroy))) {
                xefgMask |= 0x08u;
            }
            if (xefgMask != 0 && !sameModule) {
                LogInfo("xefg_hooks_installed=1; mask=0x%x", xefgMask);
            }
        }
    }

    if (dxgi || streamline) LogInfo("DXGI Present bootstrap hooks installed (dxgi_mask=0x%x, "
            "streamline_mask=0x%x, factory_method_mask=0x%x)",
            exportMask, streamlineExportMask,
            g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire));

    // dxgi.dll 尚未加载时也允许后台线程等待加载器通知后再安装导出钩子
    // Allow startup to succeed even before dxgi.dll loads so the worker installs export hooks upon loader notification
    return dxgi == nullptr || exportMask != 0 || streamlineExportMask != 0 ||
        g_dxgiFactoryMethodHookStatusMask.load(std::memory_order_acquire) != 0;
}

} // namespace

// 重建后后端仍可能缓存旧地址。只向回调传递捕获表中仍有效的接口。
// The backend can outlive its old swap chain. Only forward a live view to a resize callback.
Microsoft::WRL::ComPtr<IDXGISwapChain> HoldCapturedChain(IDXGISwapChain* key) {
    std::unique_lock lock(g_capturedD3D12QueueMutex, std::try_to_lock);
    if (!lock || !key) return {};
    for (const auto& capture : g_capturedD3D12Queues) {
        if (capture.appWatch.chain.Get() == key) return capture.appWatch.chain;
        if (capture.nativeWatch.chain.Get() == key) return capture.nativeWatch.chain;
    }
    return {};
}

bool PresentTarget::Current(const char* stage) const {
    if (!queue || !chain3) return false;
    const UINT current = chain3->GetCurrentBackBufferIndex();
    const auto live = g_captureRevision.load(std::memory_order_acquire);
    if (index == current && revision == live && !g_resizeInProgress.load(std::memory_order_acquire))
        return true;
    static std::atomic<ULONGLONG> nextLog{0};
    const auto now = GetTickCount64();
    auto next = nextLog.load(std::memory_order_relaxed);
    if (now >= next && nextLog.compare_exchange_strong(next, now + 5000, std::memory_order_relaxed)) {
        LogWarn("present_target_skipped=1; stage=%s; chain=%s; source=%s; revision=%llu; live=%llu; "
                "selected=%u; current=%u", stage, native ? "inner" : "app", Source(),
                static_cast<unsigned long long>(revision), static_cast<unsigned long long>(live), index, current);
    }
    return false;
}

namespace {

// 启动失败回滚：逆序禁用并移除已安装的导出/工厂方法/交换链钩子、注销模块通知、释放保留模块并清空回调，恢复到未启动状态。
// Roll back a failed engine start: disable and remove installed export/factory-method/swap-chain hooks in reverse order,
// unregister module notifications, free retained modules and clear callbacks, restoring the not-started state.
// 跳板保留至进程退出（见 RemoveFunctionHooks），因此即使在途回调未完全排空也可以安全移除钩子记录。
// Trampolines are retained until process exit (see RemoveFunctionHooks), so the hook records can be removed safely even when
// in-flight callbacks have not fully drained.
void RollbackFailedEngineStart() {
    SetRuntimeHooksTeardownState(kRuntimeHooksTeardownStarted);
    std::vector<FunctionHook*> hooks = {
        &g_xefgDestroyHook,
        &g_xefgGetSwapChainPtrHook,
        &g_xefgInitFromSwapChainDescHook,
        &g_xefgInitFromSwapChainHook,
        &g_createStreamlineDxgiFactory2ExportHook,
        &g_createStreamlineDxgiFactory1ExportHook,
        &g_createStreamlineDxgiFactoryExportHook,
        &g_createDxgiFactory2ExportHook,
        &g_createDxgiFactory1ExportHook,
        &g_createDxgiFactoryExportHook,
    };
    Resize1Hooks::AppendHooks(hooks);
    ResizeHooks::AppendHooks(hooks);
    ColorHooks::AppendHooks(hooks);
    Present1Hooks::AppendHooks(hooks);
    PresentHooks::AppendHooks(hooks);
    CompositionFactoryHooks::AppendHooks(hooks);
    CoreFactoryHooks::AppendHooks(hooks);
    HwndFactoryHooks::AppendHooks(hooks);
    FactoryHooks::AppendHooks(hooks);
    if (!DisableFunctionHooks(hooks)) {
        LogError("engine_start_rollback_disable_failed=1");
    }
    (void)WaitForRuntimeHookCallsToDrain(1000);
    if (!RemoveFunctionHooks(hooks)) {
        LogError("engine_start_rollback_remove_failed=1");
    }
    StopModuleNotifications();
    ClearCreatedQueues();
    ClearXefgState();
    if (g_xefgRetained) { FreeLibrary(g_xefgRetained); g_xefgRetained = nullptr; }
    if (g_streamlineRetained) { FreeLibrary(g_streamlineRetained); g_streamlineRetained = nullptr; }
    if (g_dxgiRetained) { FreeLibrary(g_dxgiRetained); g_dxgiRetained = nullptr; }
    g_nativeProbeAllowed = false;
    g_dxgiExportHookStatusMask.store(0, std::memory_order_release);
    g_streamlineDxgiExportHookStatusMask.store(0, std::memory_order_release);
    g_dxgiFactoryMethodHookStatusMask.store(0, std::memory_order_release);
    g_dxgiSwapChainHookStatusMask.store(0, std::memory_order_release);
    g_streamlineExportHookAttemptModule.store(nullptr, std::memory_order_release);
    g_streamlineUnavailableLoggedMask.store(0, std::memory_order_release);
    g_xefgHookAttemptModule.store(nullptr, std::memory_order_release);
    g_xefgRetryAfterTick.store(0, std::memory_order_release);
    g_selfModule = nullptr;
    g_prepareCb = nullptr;
    g_renderCb = nullptr;
    g_hasPreFgLayersCb = nullptr;
    g_closeCb = nullptr;
    SetRuntimeHooksTeardownState(kRuntimeHooksActive);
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
                                  PresentRequestCloseCallback closeCb, bool allowWindowDiscovery,
                                  bool isolateComposition,
                                  PresentPreFgHasLayersCallback hasPreFgLayersCb) {
    g_observeOnly.store(allowWindowDiscovery, std::memory_order_release);
    g_selfModule = selfModule;
    g_prepareCb = std::move(prepareCb);
    g_renderCb = std::move(renderCb);
    g_hasPreFgLayersCb = std::move(hasPreFgLayersCb);
    g_closeCb = std::move(closeCb);
    g_preFgActiveLogged.store(false, std::memory_order_release);
    g_preFgFallbackLoggedMask.store(0, std::memory_order_release);
    g_firstCaptureLogged.store(false, std::memory_order_release);
    g_rendererRetryAfterTick.store(0, std::memory_order_release);
    g_dxgiFactoryMethodHookStatusMask.store(0, std::memory_order_release);
    g_dxgiSwapChainHookStatusMask.store(0, std::memory_order_release);
    g_streamlineFactoryRetryAfterTick.store(0, std::memory_order_release);
    g_streamlineUnavailableLoggedMask.store(0, std::memory_order_release);
    g_postFgOverlayReady.store(false, std::memory_order_release);
    g_postFgAppChainState.store(-1, std::memory_order_release);
    g_postFgLogged.store(false, std::memory_order_release);
    g_swapChainIntegrityPollTick.store(0, std::memory_order_release);
    g_lastIntegrityPresentEntries.store(0, std::memory_order_release);
    g_swapChainRebindLogTick.store(0, std::memory_order_release);
    g_swapChainEntryLogTick.store(0, std::memory_order_release);
    g_swapChainSnapshotLogTick.store(0, std::memory_order_release);
    g_engineStartTick.store(GetTickCount64(), std::memory_order_release);
    {
        std::lock_guard lock(g_gameSwapChainHookMutex);
        g_chainHooks = {};
    }
    SetRuntimeHooksTeardownState(kRuntimeHooksActive);

    const MH_STATUS mhInit = MH_Initialize();
    if (mhInit != MH_OK && mhInit != MH_ERROR_ALREADY_INITIALIZED) {
        LogWarn("MH_Initialize failed: %d", static_cast<int>(mhInit));
        // 启动失败回滚：清空已保存的回调与模块句柄，不留下半启动状态
        // Roll back the failed start: clear the stored callbacks and module handle so no half-started state remains
        g_selfModule = nullptr;
        g_prepareCb = nullptr;
        g_renderCb = nullptr;
        g_hasPreFgLayersCb = nullptr;
        g_closeCb = nullptr;
        return false;
    }

    const bool isolated = allowWindowDiscovery && isolateComposition;
    g_isolatedComposition.store(isolated, std::memory_order_release);
    if (isolated) {
        LogInfo("direct_composition_isolated=1; dxgi_hooks=off; window_source=EnumWindows");
        return true;
    }
    if (!allowWindowDiscovery) LogInfo("present_target_validation=1");
    StartModuleNotifications();
    // 启动实现为事务：导出钩子安装失败且不允许窗口发现时，逆序回滚已安装的钩子、模块通知与保留模块
    // Start is transactional: when export-hook installation fails and window discovery is not allowed, roll back the installed
    // hooks, module notifications and retained modules in reverse order
    if (!InstallDxgiFactoryExportHooks() && !allowWindowDiscovery) {
        RollbackFailedEngineStart();
        return false;
    }
    return true;
}

// 轮询晚加载的 Streamline：导出或 factory 方法尚缺时，在同一模块句柄上按冷却时间补装
// Poll for late-loaded Streamline: retry missing exports or factory methods on the same module handle after a cooldown
HANDLE DxgiPresentHookEngine::ModuleNotificationEvent() const noexcept { return g_moduleWake; }

void DxgiPresentHookEngine::PollLateLoadedStreamline() {
    if (g_isolatedComposition.load(std::memory_order_acquire)) return;
    if (!IsRuntimeHooksActive()) return;
    const HMODULE streamline = GetModuleHandleW(L"sl.interposer.dll");
    const std::uint32_t dxgiExports = g_dxgiExportHookStatusMask.load(
        std::memory_order_acquire);
    if (streamline && streamline != g_streamlineExportHookAttemptModule.load(
                                        std::memory_order_acquire)) {
        (void)InstallDxgiFactoryExportHooks(false);
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (now < g_streamlineFactoryRetryAfterTick.load(
                  std::memory_order_acquire)) return;
    g_streamlineFactoryRetryAfterTick.store(now + 2000,
                                            std::memory_order_release);
    const std::uint32_t exports = g_streamlineDxgiExportHookStatusMask.load(
        std::memory_order_acquire);
    const std::uint32_t factory = g_dxgiFactoryMethodHookStatusMask.load(
        std::memory_order_acquire);
    const bool delayedProbeReady =
        now - g_engineStartTick.load(std::memory_order_acquire) >= 2000;
    if (dxgiExports == 0 || (streamline && exports == 0) ||
        (delayedProbeReady && factory == 0 &&
         g_dxgiSwapChainHookStatusMask.load(std::memory_order_acquire) == 0)) {
        (void)InstallDxgiFactoryExportHooks(delayedProbeReady);
    }
}

// 后台线程周期校验交换链钩子完整性：帧生成代理替换虚表或改写槽位后，给新目标增量补装内联钩子，恢复 Present 调用链
// Periodic background verification of swap-chain hook integrity: after a frame-generation proxy swaps vtables or rewires slots, additively reinstalls inline hooks on the new targets to restore the Present call chain
void DxgiPresentHookEngine::PollSwapChainHookIntegrity() {
    if (g_isolatedComposition.load(std::memory_order_acquire)) return;
    if (!IsRuntimeHooksActive()) return;
    const ULONGLONG now = GetTickCount64();
    if (now < g_swapChainIntegrityPollTick.load(std::memory_order_relaxed)) return;
    g_swapChainIntegrityPollTick.store(now + 1000, std::memory_order_relaxed);
    // resize 期间交换链可能重建，跳过本轮；有钩子回调在途时也不改写函数入口，避免与渲染线程撕裂
    // Skip rounds during resizes when chains may be rebuilt, and never patch function entries while hook callbacks are in flight, avoiding tears with the render thread
    if (g_resizeInProgress.load(std::memory_order_acquire) != 0) return;
    if (GetActiveRuntimeHookCallCount() != 0) return;
    const std::uint64_t entries = g_presentEntryCount.load(std::memory_order_relaxed);
    const bool presentProgressing =
        entries != g_lastIntegrityPresentEntries.load(std::memory_order_relaxed);
    g_lastIntegrityPresentEntries.store(entries, std::memory_order_relaxed);
    // Present 入口计数停滞且钩子自认已安装：限频输出完整性快照，把"钩子不在链上"的机制留进日志
    // Present entry counter stalled while hooks believe they are installed: emit a rate-limited integrity snapshot so the bypass mechanism is captured in the log
    if (!presentProgressing && IsSwapChainHooked() &&
        now >= g_swapChainSnapshotLogTick.load(std::memory_order_relaxed)) {
        g_swapChainSnapshotLogTick.store(now + 30000, std::memory_order_relaxed);
        LogWatchedSwapChainIntegritySnapshot();
    }
    for (const auto& sample : SnapshotSwapChainHooks()) {
        if (sample.key) VerifyWatchedSwapChainHook(sample, presentProgressing);
    }
}

// 输出全部观察链的钩子完整性快照，供 prepare_callback_absent 告警等诊断点调用
// Log hook-integrity snapshots for all watched chains, for diagnostics points such as the prepare_callback_absent warning
void DxgiPresentHookEngine::LogSwapChainIntegritySnapshot() {
    if (!IsRuntimeHooksActive()) return;
    LogWatchedSwapChainIntegritySnapshot();
}

// 获取已捕获的游戏窗口句柄
// Get the captured game window handle
HWND DxgiPresentHookEngine::GetCapturedGameWindow() const noexcept {
    return g_overlayGameWindow.load(std::memory_order_acquire);
}

// 交换链是否同时具有可呈现与可 resize 的钩子
// Whether the swap chain has both presenting and resizing hooks available
bool DxgiPresentHookEngine::IsSwapChainHooked() const noexcept {
    return HasDrawableSwapChainHooks(
        g_dxgiSwapChainHookStatusMask.load(std::memory_order_acquire));
}

// 预热共享 GPU 绘制资源与合成着色器，避免首次打开菜单时卡顿。
// Prewarm shared GPU drawing resources and composite shaders to avoid first-open hitches.
void DxgiPresentHookEngine::Prewarm() noexcept {
    g_backend.PrewarmSharedResources();
    g_preFgBackend.PrewarmSharedResources();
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

// 获取当前绑定的 DXGI 色彩空间；呈现后端未绑定时返回 -1
// Get the currently bound DXGI color space; -1 while the present backend is unbound
int DxgiPresentHookEngine::GetBoundColorSpace() const noexcept {
    return g_backend.GetBoundColorSpace();
}

// 查询最近一帧的呈现统计，空指针参数表示调用方不需要该项
// Query the latest present statistics, a null argument means the caller does not need that value
void DxgiPresentHookEngine::GetFrameStats(std::uint64_t* out_frame_index, std::int64_t* out_present_qpc,
                                          double* out_qpc_frequency, float* out_frame_seconds) const noexcept {
    const auto frame = g_frameStats.Read();
    if (out_frame_index) *out_frame_index = frame.index;
    if (out_present_qpc) *out_present_qpc = frame.qpc;
    if (out_qpc_frequency) *out_qpc_frequency = frame.frequency;
    if (out_frame_seconds) *out_frame_seconds = frame.seconds;
}

// 读取帧号计数器：自进程启动以来被接受的呈现帧数，单调递增且不随统计快照重置
// Read the frame counter: accepted presented frames since process start, monotonically increasing and not reset with the stats snapshot
std::uint64_t DxgiPresentHookEngine::GetFrameCounter() const noexcept {
    return g_presentedFrameCounter.load(std::memory_order_relaxed);
}

// 游戏帧平均亮度：直接转发给 PRESENT 后端；后端未绑定时返回中性值 0.5。
// Average game-frame brightness: forwarded to the PRESENT backend; returns the neutral 0.5 when unbound.
float DxgiPresentHookEngine::GetGameFrameBrightness() const noexcept {
    return g_backend.GetGameFrameBrightness();
}

void DxgiPresentHookEngine::SetAutoOpacityGameFrameDemand(bool wanted) noexcept {
    g_backend.SetAutoOpacityGameFrameDemand(wanted);
}

// 读取 Present 入口累计调用次数：为 0 表示我们的钩子从未进入调用链，非 0 而准备回调未执行表示内部提前返回
// Read the cumulative Present entry count: zero means our hook never entered the chain, while a non-zero count
// with no prepare-callback run means the overlay path returned early inside
std::uint64_t DxgiPresentHookEngine::GetPresentEntryCount() const noexcept {
    return g_presentEntryCount.load(std::memory_order_relaxed);
}

// 读取呈现后端绑定状态：只读取发布会话的标量，不触碰正在重建的 GPU 资源
// Read the present-backend binding state: only published scalars, never GPU resources being rebuilt
DxgiPresentHookEngine::BackendSnapshot DxgiPresentHookEngine::GetBackendSnapshot() const noexcept {
    std::lock_guard lock(g_snapshotMutex);
    return g_backendSnapshot;
}

// 停止钩子引擎：逆序卸载全部钩子、等待回调排空、释放后端与捕获表
// Stop the hook engine: uninstall all hooks in reverse order, drain in-flight callbacks, release the backend and capture table
bool DxgiPresentHookEngine::Stop() {
    std::lock_guard stopLock(g_engineStopMutex);
    // 已彻底停止直接返回成功；处于 TeardownStarted 说明上一次停止中途失败（本锁排除了"正在停止"的并发情况），允许重试。
    // Already fully stopped returns success; TeardownStarted means the previous stop failed midway (this lock rules out a
    // concurrent in-progress stop), so a retry is allowed.
    if (GetRuntimeHooksTeardownState() == kRuntimeHooksTornDown) return true;

    g_dxgiSwapChainHookStatusMask.store(0, std::memory_order_release);
    g_streamlineFactoryRetryAfterTick.store(0, std::memory_order_release);
    SetRuntimeHooksTeardownState(kRuntimeHooksTeardownStarted);
    StopModuleNotifications();
    std::lock_guard bootstrapLock(g_bootstrapMutex);

    // 消费者 → 提供者逆序卸载（对齐 CrimsonRoute UninstallPresentHooks）
    // Uninstall hooks in reverse consumer-to-provider order (aligned with CrimsonRoute UninstallPresentHooks)
    std::vector<FunctionHook*> runtimeHooks = {
        &g_xefgDestroyHook,
        &g_xefgGetSwapChainPtrHook,
        &g_xefgInitFromSwapChainDescHook,
        &g_xefgInitFromSwapChainHook,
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
        std::unique_lock<std::timed_mutex> lock(g_overlayRenderMutex, std::defer_lock);
        const ULONGLONG lockStart = GetTickCount64();
        while (!lock.try_lock()) {
            if (GetTickCount64() - lockStart >= 2000) break;
            Sleep(1);
        }
        if (!lock.owns_lock()) return false;
        const auto gpuStart = GetTickCount64();
        while (!g_preFgBackend.TryReleaseGpuResourcesWithoutWait() ||
               !g_backend.TryReleaseGpuResourcesWithoutWait()) {
            if (GetTickCount64() - gpuStart >= 5000) return false;
            Sleep(1);
        }
        g_preFgBackend.ReleaseAll();
        g_preFgRetryAfterTick = 0;
        g_backend.ReleaseAll();
        g_retireBackend = false;
        PublishBackendOnExit publish;
    }
    {
        RetiredCaptures retired;
        std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
        for (CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
            retired.Take(captured);
        }
    }
    g_postFgOverlayReady.store(false, std::memory_order_release);
    g_postFgLogged.store(false, std::memory_order_release);

    g_dxgiExportHookStatusMask.store(0, std::memory_order_release);
    g_streamlineDxgiExportHookStatusMask.store(0, std::memory_order_release);
    g_streamlineExportHookAttemptModule.store(nullptr,
                                              std::memory_order_release);
    g_streamlineUnavailableLoggedMask.store(0, std::memory_order_release);
    g_xefgHookAttemptModule.store(nullptr, std::memory_order_release);
    g_xefgRetryAfterTick.store(0, std::memory_order_release);
    g_dxgiFactoryMethodHookStatusMask.store(0, std::memory_order_release);
    g_colorUpdatePending.store(false, std::memory_order_release);
    g_presentColorSpaceHintIdentity = 0;
    g_presentColorSpaceHint.store(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709,
                                  std::memory_order_release);
    g_presentColorSpaceHintValid.store(0, std::memory_order_release);
    g_overlayGameWindow.store(nullptr, std::memory_order_release);
    g_frameStats.Reset();
    g_prepareCb = nullptr;
    g_renderCb = nullptr;
    g_hasPreFgLayersCb = nullptr;
    g_closeCb = nullptr;
    g_preFgActiveLogged.store(false, std::memory_order_release);
    g_preFgFallbackLoggedMask.store(0, std::memory_order_release);

    SetRuntimeHooksTeardownState(kRuntimeHooksTornDown);

    ClearCreatedQueues();
    ClearXefgState();
    if (g_xefgRetained) { FreeLibrary(g_xefgRetained); g_xefgRetained = nullptr; }
    if (g_streamlineRetained) { FreeLibrary(g_streamlineRetained); g_streamlineRetained = nullptr; }
    if (g_dxgiRetained) { FreeLibrary(g_dxgiRetained); g_dxgiRetained = nullptr; }
    g_nativeProbeAllowed = false;
    return true;
}

#ifdef CMM_UNIT_TESTS
namespace testing {

// 用真实交换链接口验证转发参数、返回码、重入和观察模式隔离。
// Exercise forwarding, return codes, reentry and observer isolation with real swap-chain interfaces.
bool CheckResizeForwarding(IDXGISwapChain* chain, HWND window) {
    Microsoft::WRL::ComPtr<IDXGISwapChain3> chain3;
    if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&chain3)))) return false;
    const auto oldState = GetRuntimeHooksTeardownState();
    const auto oldWindow = g_overlayGameWindow.exchange(window);
    const auto oldMask = g_dxgiSwapChainHookStatusMask.exchange(kSwapChainResizeHook | kSwapChainResize1Hook);
    const bool oldObserver = g_observeOnly.exchange(false);
    SetRuntimeHooksTeardownState(kRuntimeHooksActive);
    const auto resize = [](IDXGISwapChain*, UINT count, UINT w, UINT h, DXGI_FORMAT format, UINT flags) -> HRESULT {
        return g_resizeInProgress.load() == 1 && count == 2 && w == 91 && h == 53 &&
               format == DXGI_FORMAT_UNKNOWN && flags == 7 ? DXGI_ERROR_UNSUPPORTED : E_FAIL;
    };
    const auto resize1 = [](IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, UINT,
                            const UINT* masks, IUnknown* const* queues) -> HRESULT {
        return masks && masks[0] == 3 && !queues && g_resizeInProgress.load() == 1 ? S_FALSE : E_FAIL;
    };
    const UINT mask = 3;
    const auto first = ResizeBuffersHook(resize, chain, 2, 91, 53, DXGI_FORMAT_UNKNOWN, 7);
    HRESULT second = E_FAIL;
    {
        RecordingScope reentry;
        std::lock_guard lock(g_overlayRenderMutex);
        second = ResizeBuffers1Hook(resize1, chain3.Get(), 1, 0, 0, DXGI_FORMAT_UNKNOWN, 0, &mask, nullptr);
    }
    g_observeOnly.store(true);
    const auto revision = g_captureRevision.load();
    const bool isolated = !BeginWindowReplacement(window) && !ResizeScope(chain).tracked &&
                          revision == g_captureRevision.load();
    g_observeOnly.store(oldObserver);
    g_dxgiSwapChainHookStatusMask.store(oldMask);
    g_overlayGameWindow.store(oldWindow);
    SetRuntimeHooksTeardownState(oldState);
    return first == DXGI_ERROR_UNSUPPORTED && second == S_FALSE && isolated && g_resizeInProgress.load() == 0;
}

bool CheckWindowReplacement(IDXGISwapChain* chain, IDXGISwapChain* inner, HWND window) {
    if (!CheckResizeForwarding(chain, window)) return false;
    const auto innerWindow = GetSwapChainWindow(inner);
    if (!innerWindow || innerWindow == window) return false;
    const auto prior = g_observeOnly.exchange(false);
    struct ResetObserver { bool saved; ~ResetObserver() { g_observeOnly.store(saved); } } restore{prior};
    const auto id = CanonicalComIdentityToken(chain);
    ResetCapturedSwapChains();
    const auto native = CanonicalComIdentityToken(inner);
    RegisterCapturedSwapChain(id, window);
    RegisterCapturedSwapChain(0x111, innerWindow);
    {
        std::lock_guard lock(g_capturedD3D12QueueMutex);
        g_capturedD3D12Queues[0].nativeSwapChainIdentity = native;
    }
    RestoreWatch(chain, id, g_captureRevision.load());
    RestoreWatch(inner, native, g_captureRevision.load());
    const auto before = SnapshotSwapChainHooks();
    g_observeOnly.store(true);
    const auto observerTicket = BeginWindowReplacement(window);
    g_observeOnly.store(false);
    if (observerTicket || !HoldCapturedChain(chain) || !HoldCapturedChain(inner)) return false;
    if (before[0].key != chain || !before[0].slots.present) return false;
    if (before[1].key != inner || !before[1].slots.present ||
        !HoldCapturedChain(chain) || !HoldCapturedChain(inner)) return false;
    const auto first = BeginWindowReplacement(window);
    if (SelectPresentTarget(chain, id).chain || SelectPresentTarget(inner, native).chain) return false;
    if (HoldCapturedChain(chain) || HoldCapturedChain(inner)) return false;
    if (!first || BeginWindowReplacement(window) || SnapshotSwapChainHooks()[0].key) return false;
    FinishWindowReplacement(first, false);
    RestoreWatch(chain, id, before[0].revision);
    if (HoldCapturedChain(chain)) return false;
    RestoreWatch(chain, id, g_captureRevision.load());
    RestoreWatch(inner, native, g_captureRevision.load());
    const auto restored = SnapshotSwapChainHooks();
    if (restored[0].key != chain || restored[1].key != inner) return false;
    const auto second = BeginWindowReplacement(window);
    FinishWindowReplacement(second, true);
    const bool passed = second && first != second && !CountCapturedSwapChainsForWindow(window) &&
        CountCapturedSwapChainsForWindow(innerWindow) == 1 && before[0].revision != g_captureRevision.load();
    ResetCapturedSwapChains();
    return passed;
}

bool CheckSwapChainHookCache() {
    SwapChainHookCache cache;
    auto* outer = reinterpret_cast<IDXGISwapChain*>(1);
    auto* inner = reinterpret_cast<IDXGISwapChain*>(2);
    const SwapChainHookSlots slotsA{reinterpret_cast<const void*>(0x1000),
                                    nullptr, nullptr, nullptr, nullptr};
    const SwapChainHookSlots slotsB{reinterpret_cast<const void*>(0x2000),
                                    nullptr, nullptr, nullptr, nullptr};
    cache.Record(outer, outer, true, 0, slotsA);
    cache.Record(inner, outer, true, 0, slotsA);
    for (int i = 0; i < 10000; ++i) {
        const auto* hit = cache.Find(i % 2 ? outer : inner, outer);
        if (!hit || !hit->drawable) return false;
    }
    if (cache.Find(inner, inner)) return false;
    // 槽位目标变化必须能被比较出来，驱动后台校验补装
    // Slot-target changes must be detectable by comparison to drive background reinstallation
    if (cache.Find(outer, outer)->slots == slotsB) return false;
    if (!(cache.Find(outer, outer)->slots == slotsA)) return false;
    cache.Record(inner, outer, false, 10, slotsB);
    const auto* retry = cache.Find(inner, outer);
    return retry && !retry->drawable && retry->retryAfter == 1010 &&
           retry->slots == slotsB && cache.Find(outer, outer)->drawable &&
           cache.Find(outer, outer)->slots == slotsA;
}

// 测试入口：转发到内部的交换链钩子组合判定
// Test entry: forwards to the internal swap-chain hook combination predicate
bool HasDrawableSwapChainHooks(std::uint32_t mask) {
    return cmm::hook::HasDrawableSwapChainHooks(mask);
}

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
    RetiredCaptures retired;
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    for (CapturedD3D12Queue& captured : g_capturedD3D12Queues)
        retired.Take(captured);
    g_nextCapturedD3D12QueueSlot = 0;
}

// 测试入口：按真实捕获路径的选槽规则登记交换链身份
// Test entry: register an identity using the real capture slot rule
void RegisterCapturedSwapChain(std::uintptr_t identity, HWND outputWindow) {
    RetiredCaptures retired;
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    CapturedD3D12Queue* destination =
        ClaimCapturedD3D12QueueSlotLocked(identity, 0, 0, outputWindow, retired);
    retired.Take(*destination);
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
    ResizeQueues next;
    next.observed = true;
    if (valid && bufferCount <= next.buffers.size()) next.count = bufferCount;
    cmm::hook::StoreResizePresentQueues(identity, std::move(next));
}

PresentTarget TestPresentTarget(IDXGISwapChain* chain, ID3D12CommandQueue* queue) {
    PresentTarget target;
    target.chain = chain;
    target.queue = queue;
    target.revision = g_captureRevision.load(std::memory_order_acquire);
    if (queue && SUCCEEDED(chain->QueryInterface(IID_PPV_ARGS(&target.chain3))))
        target.index = target.chain3->GetCurrentBackBufferIndex();
    return target;
}

PresentTarget TestResizeTarget(IDXGISwapChain3* chain, UINT count, IUnknown* const* queues) {
    const auto identity = CanonicalComIdentityToken(chain);
    if (CapturedPresentQueueOverride(identity) == -1) RegisterCapturedSwapChain(identity, nullptr);
    CaptureResizePresentQueues(chain, count, queues);
    return SelectPresentTarget(chain, identity);
}

bool CheckNativeQueue(IDXGISwapChain3* chain, ID3D12CommandQueue* initial,
                      IUnknown* const* queues, ID3D12CommandQueue* expected) {
    const auto identity = CanonicalComIdentityToken(chain);
    ResetCapturedSwapChains();
    {
        std::lock_guard lock(g_capturedD3D12QueueMutex);
        auto& pair = g_capturedD3D12Queues[0];
        pair.appSwapChainIdentity = 1;
        pair.nativeSwapChainIdentity = identity;
        pair.nativeCommandQueue = initial;
        initial->AddRef();
    }
    CaptureResizePresentQueues(chain, 2, queues);
    StoreResizePresentQueues(1, false, 2);
    const bool matches = SelectPresentTarget(chain, identity).queue.Get() == expected;
    ResetResizePresentQueues(chain);
    const bool restored = SelectPresentTarget(chain, identity).queue.Get() == initial;
    CaptureResizePresentQueues(chain, 2, queues);
    RecordCreatedSwapChainQueue(chain, initial);
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> cached;
    cached.Attach(FindCreatedSwapChainQueue(identity));
    bool cleared = false;
    {
        RetiredNativePair retired;
        std::lock_guard lock(g_capturedD3D12QueueMutex);
        auto& pair = g_capturedD3D12Queues[0];
        retired.Take(pair);
        cleared = !pair.nativeResize.observed && !pair.nativeResize.count &&
                  !pair.nativeResize.buffers[0] && !pair.nativeCommandQueue;
    }
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> afterRetire, afterStop;
    afterRetire.Attach(FindCreatedSwapChainQueue(identity));
    RecordCreatedSwapChainQueue(chain, initial);
    ClearCreatedQueues();
    afterStop.Attach(FindCreatedSwapChainQueue(identity));
    ResetCapturedSwapChains();
    // 模拟两个 XeSS 句柄。销毁失败仍可使用旧队列，成功后只移除当前实例。
    // Exercise two XeSS handles. Failed destruction keeps the queue and success retires just one instance.
    int first{}, second{};
    StoreXefgContext(&first, nullptr, initial, false);
    auto* otherQueue = expected ? expected : initial;
    StoreXefgContext(&second, nullptr, otherQueue, false);
    const auto destroy = g_originalXefgDestroy;
    g_originalXefgDestroy = [](void*) { return -1; };
    const bool kept = XefgDestroyHook(&first) == -1 && ReadXefgContext(&first, nullptr).queue.Get() == initial;
    g_originalXefgDestroy = [](void*) { return 0; };
    const bool removed = XefgDestroyHook(&first) == 0 && !ReadXefgContext(&first, nullptr).queue &&
        ReadXefgContext(&second, nullptr).queue.Get() == otherQueue && !ReadXefgContext(nullptr, nullptr).queue;
    g_originalXefgDestroy = destroy;
    RemoveXefgHandle(&second);
    return kept && removed && matches && restored && cleared && cached.Get() == initial && !afterRetire && !afterStop;
}

// 测试入口：读取记录当前使用的队列来源
// Test entry: read which queue source a record currently uses
int CapturedPresentQueueOverride(std::uintptr_t identity) {
    std::lock_guard<std::mutex> lock(g_capturedD3D12QueueMutex);
    for (const CapturedD3D12Queue& captured : g_capturedD3D12Queues) {
        if (identity != 0 && captured.appSwapChainIdentity == identity)
            return !captured.appResize.observed ? 0 : (captured.appResize.count ? 1 : 2);
    }
    return -1;
}

} // namespace testing
#endif

} // namespace cmm::hook
