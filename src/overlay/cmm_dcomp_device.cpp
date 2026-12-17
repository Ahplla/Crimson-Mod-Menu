#include "cmm_dcomp_device.h"

#include "cmm_dcomp_render_target.h"
#include "cmm_font_stack.h"
#include "cmm_overlay_input.h"
#include "cmm_overlay_renderer.h"
#include "cmm_frame_work.h"
#include "rendering/cmm_native_composition.h"
#include "hook/cmm_dxgi_present_hook.h"

#include "../bridge/cmm_i18n.h"
#include "rendering/cmm_gfx.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cwchar>

// 本文件用 Crimson Route 的独立 DComp 设备与透明宿主生命周期替换 CMM 旧交换链 DComp 后备。
// This file replaces the old CMM swap-chain DComp fallback with Crimson Route's independent DComp device and transparent host lifecycle.
namespace cmm {
namespace {

using Microsoft::WRL::ComPtr;

// 合成交换链的颜色空间：按缓冲格式显式选定，不依赖驱动或 DWM 的默认值。
// 判断与 hooked D3D12/D3D11 路径的 EffectiveColorSpace 一致，但只作用于本文件自己的合成链。
// The composition swap chain's colour space, chosen explicitly from the buffer format instead of trusting the
// driver or DWM default. The decisions match EffectiveColorSpace on the hooked D3D12/D3D11 paths and apply only
// to the composition chain owned here.
struct CompositionColorSpace {
    DXGI_COLOR_SPACE_TYPE value = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
    // 线性 scRGB：提交前必须按 SDR 白点做一次线性缩放；sRGB 与 PQ 都不能再乘。
    // Linear scRGB, which needs exactly one linear scale by the SDR white point at submit; sRGB and PQ must not.
    bool linearScRgb = false;
};

// FP16 合成链的参考白点；只有线性 scRGB 分支使用它，今天创建的 BGRA8 链永远走 sRGB。
// The reference white for an FP16 composition chain; only the linear scRGB branch uses it, because the BGRA8
// chain created today always takes sRGB.
constexpr float kCompositionSdrWhiteNits = 200.0f;

CompositionColorSpace PickCompositionColorSpace(DXGI_FORMAT format) noexcept {
    CompositionColorSpace chosen{};
    switch (format) {
        case DXGI_FORMAT_R16G16B16A16_FLOAT:
            // FP16 缓冲是线性 scRGB：由着色器按白点缩放，颜色值本身不带编码。
            // An FP16 buffer is linear scRGB: the shader scales by the white point and the values carry no encoding.
            chosen.value = DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709;
            chosen.linearScRgb = true;
            break;
        case DXGI_FORMAT_R10G10B10A2_UNORM:
            // 10bit 缓冲按 HDR10 PQ 全范围标注，内容必须已是 PQ 编码值。
            // A 10-bit buffer is tagged HDR10 PQ full range, so its content must already be PQ encoded.
            chosen.value = DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
            chosen.linearScRgb = false;
            break;
        default:
            // 8bit BGRA 就是 SDR sRGB，也就是本路径实际创建的格式。
            // An 8-bit BGRA buffer is SDR sRGB, which is the format this path actually creates.
            chosen.value = DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709;
            chosen.linearScRgb = false;
            break;
    }
    return chosen;
}

constexpr wchar_t kOverlayHostClassName[] = L"CrimsonModMenu.IndependentOverlayHost";

template <typename Interface>
void ReleaseOverlayCom(Interface** value) {
    if (!value || !*value) return;
    (*value)->Release();
    *value = nullptr;
}

// 独立透明宿主不参与命中测试，CMM 输入仍由既有钩子完成。
// The independent transparent host never participates in hit testing; existing hooks continue to own CMM input.
LRESULT CALLBACK TransparentOverlayWindowProcedure(HWND window, UINT message,
                                                   WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (message == WM_ACTIVATE) return 0;
    return DefWindowProcW(window, message, wParam, lParam);
}

bool RectVisible(HWND game) {
    RECT client{};
    return game && IsWindow(game) && IsWindowVisible(game) && !IsIconic(game) &&
           GetClientRect(game, &client) && client.right > 0 && client.bottom > 0;
}

bool IsGameExecutable() {
    wchar_t path[32768];
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length >= ARRAYSIZE(path)) return false;
    const auto separator = std::wcsrchr(path, L'\\');
    return _wcsicmp(separator ? separator + 1 : path, L"CrimsonDesert.exe") == 0;
}

struct GameWindowSearch {
    HWND best = nullptr;
    std::uint64_t area = 0;
};

BOOL CALLBACK InspectGameWindow(HWND window, LPARAM parameter) {
    DWORD processId = 0;
    GetWindowThreadProcessId(window, &processId);
    if (processId != GetCurrentProcessId() || GetWindow(window, GW_OWNER) ||
        !RectVisible(window) || !IsWindowEnabled(window)) return TRUE;
    const auto extended = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (extended & (WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT))
        return TRUE;
    // 仅考虑由游戏主模块注册的窗口类，排除系统控件、控制台及模组辅助窗口。
    // Require a class registered by the game executable to exclude system controls, consoles and mod helpers.
    if (reinterpret_cast<HMODULE>(GetClassLongPtrW(window, GCLP_HMODULE)) != GetModuleHandleW(nullptr))
        return TRUE;
    wchar_t name[256];
    if (!GetClassNameW(window, name, ARRAYSIZE(name))) return TRUE;
    for (const auto* marker : {L"Overlay", L"Splash", L"Crash", L"Console"}) {
        if (FindStringOrdinal(FIND_FROMSTART, name, -1, marker, -1, TRUE) >= 0) return TRUE;
    }
    RECT rect{};
    if (!GetClientRect(window, &rect) || rect.right <= 0 || rect.bottom <= 0) return TRUE;
    const auto area = static_cast<std::uint64_t>(rect.right) * rect.bottom;
    auto& search = *reinterpret_cast<GameWindowSearch*>(parameter);
    if (area > search.area) {
        search.best = window;
        search.area = area;
    } else if (area == search.area) {
        search.best = nullptr;
    }
    return TRUE;
}

} // namespace

struct DcompBackend::Impl {
    // 图形设备代次按 CR 的生命周期发布，配置与列表入口只读取原子快照。
    // Graphics-device generations follow the CR lifecycle; configuration and list entry points only read atomic snapshots.
    struct PublishedState {
        std::atomic<HWND> gameWindow{nullptr};
        std::atomic<HWND> hostWindow{nullptr};
        std::atomic<std::uint64_t> generation{0};
        std::atomic<UINT> width{0};
        std::atomic<UINT> height{0};
    };

    HMODULE module = nullptr;
    HWND game = nullptr;
    HWND window = nullptr;
    bool classOwned = false;
    UINT width = 0;
    UINT height = 0;
    ULONGLONG nextDiscovery = 0;
    ULONGLONG retryAfter = 0;
    std::function<bool(HWND)> prepare;
    hook::PresentRenderCallback render;
    std::uint64_t generation = 0;
    PublishedState published;

    ComPtr<ID3D11Device> d3d11Device;
    ComPtr<ID3D11DeviceContext> d3d11Context;
    ComPtr<IDCompositionDesktopDevice> compositionDevice;
    ComPtr<IDCompositionTarget> compositionTarget;
    ComPtr<IDCompositionVisual2> compositionVisual;
    // 合成交换链取代旧的 DComp surface：DirectComposition 只消费 DXGI 后台缓冲。
    // The composition swap chain replaces the old DComp surface: DirectComposition consumes the DXGI back buffer.
    ComPtr<IDXGISwapChain1> compositionSwapChain;
    // 本代合成链选定的颜色空间：创建与重建时写入，提交时按它决定是否换算。
    // The colour space chosen for this composition chain generation: written on create and resize, and read
    // at submit to decide whether a conversion applies.
    CompositionColorSpace compositionColorSpace{};
    // 记录式绘制目标：界面绘制先折成实例批次，再由 GPU 提交器一次画进后台缓冲。
    // The recording drawing target: UI drawing folds into an instance batch that the GPU submitter draws in one call.
    gfx::Surface drawingTarget;
    rendering::GpuDrawBatch batch;
    rendering::GpuDraw11 gpuDraw;
    ComPtr<ID3D12Device> hudDevice;
    ComPtr<ID3D12CommandQueue> hudQueue;
    ComPtr<IDXGISwapChain3> hudSwapChain;
    hook::PresentBackend nativeHud;
    bool nativeHudVisible = false;
    ULONGLONG nextNativeHudAttempt = 0;
    bool surfaceHasContent = false;
    bool clearAfterResize = false;

    // 释放全部 DComp 与 gfx 图形对象。
    // Release all DComp and gfx graphics objects.
    void ReleaseGraphics() {
        ReleaseDeviceOnly();
        width = 0;
        height = 0;
    }

    // 按 CR 的后端销毁顺序释放 DComp、gfx 批次与 D3D11 设备。
    // Release DComp, the gfx batch and D3D11 devices in the Crimson Route backend teardown order.
    void ReleaseDeviceOnly() {
        published.gameWindow.store(nullptr, std::memory_order_release);
        cr_output::ClearDcompTarget();
        nativeHud.ReleaseGpuResources(true);
        if (!nativeHud.IsBound()) {
            hudSwapChain.Reset();
            hudQueue.Reset();
            hudDevice.Reset();
        }
        nativeHudVisible = false;
        // 绘制目标只借用设备内的批次，先解绑再回收资源。
        // The drawing target only borrows the in-device batch, so unbind before releasing anything.
        drawingTarget.Detach();
        if (d3d11Device) OverlayRenderer::Instance().Release();
        batch = rendering::GpuDrawBatch{};
        gpuDraw = rendering::GpuDraw11{};
        ReleaseOverlayCom(compositionSwapChain.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(compositionVisual.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(compositionTarget.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(compositionDevice.ReleaseAndGetAddressOf());
        if (d3d11Context) {
            d3d11Context->ClearState();
            d3d11Context->Flush();
        }
        ReleaseOverlayCom(d3d11Context.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(d3d11Device.ReleaseAndGetAddressOf());
        surfaceHasContent = false;
        clearAfterResize = false;
    }

    // 销毁透明宿主窗口并注销本实例创建的窗口类。
    // Destroy the transparent host window and unregister the window class owned by this instance.
    void ReleaseWindow() {
        if (window && GetWindowThreadProcessId(window, nullptr) == GetCurrentThreadId() &&
            reinterpret_cast<WNDPROC>(GetClassLongPtrW(window, GCLP_WNDPROC)) == TransparentOverlayWindowProcedure)
            DestroyWindow(window);
        window = nullptr;
        published.hostWindow.store(nullptr, std::memory_order_release);
        published.width.store(0, std::memory_order_release);
        published.height.store(0, std::memory_order_release);
        if (classOwned) {
            UnregisterClassW(kOverlayHostClassName, module);
        }
        classOwned = false;
    }

    // 创建或同步透明宿主窗口的位置、尺寸和扩展样式。
    // Create or synchronize the position, size and extended style of the transparent host window.
    bool EnsureWindow(HWND gameWindow, int requestedWidth, int requestedHeight) {
        if (!gameWindow || requestedWidth <= 0 || requestedHeight <= 0) return false;
        const UINT requestedU = static_cast<UINT>(requestedWidth);
        const UINT requestedH = static_cast<UINT>(requestedHeight);
        if (!window) {
            WNDCLASSW windowClass{};
            windowClass.lpfnWndProc = TransparentOverlayWindowProcedure;
            windowClass.hInstance = module ? module : GetModuleHandleW(nullptr);
            windowClass.lpszClassName = kOverlayHostClassName;
            SetLastError(ERROR_SUCCESS);
            const ATOM registered = RegisterClassW(&windowClass);
            if (!registered && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
            WNDCLASSW existing{};
            if (!registered &&
                (!GetClassInfoW(windowClass.hInstance, kOverlayHostClassName, &existing) ||
                 existing.lpfnWndProc != TransparentOverlayWindowProcedure)) {
                return false;
            }
            classOwned = registered != 0;
            window = CreateWindowExW(
                WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY |
                    WS_EX_NOREDIRECTIONBITMAP,
                kOverlayHostClassName, L"Crimson Mod Menu Overlay",
                WS_CHILD | WS_VISIBLE, 0, 0, requestedWidth, requestedHeight,
                gameWindow, nullptr, windowClass.hInstance, nullptr);
            if (!window) {
                ReleaseWindow();
                return false;
            }
            EnableWindow(window, FALSE);
            ShowWindow(window, SW_SHOWNOACTIVATE);
            published.hostWindow.store(window, std::memory_order_release);
            width = 0;
            height = 0;
        }
        if (GetParent(window) != gameWindow) return false;
        if (width != requestedU || height != requestedH) {
            if (!SetWindowPos(window, HWND_TOP, 0, 0, requestedWidth, requestedHeight,
                              SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
                return false;
            }
            width = requestedU;
            height = requestedH;
            published.width.store(width, std::memory_order_release);
            published.height.store(height, std::memory_order_release);
        }
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_EXSTYLE);
        const LONG_PTR desired = style | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE;
        if (desired != style) {
            SetWindowLongPtrW(window, GWL_EXSTYLE, desired);
            SetWindowPos(window, nullptr, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                             SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        }
        if (IsWindowEnabled(window)) EnableWindow(window, FALSE);
        return true;
    }

    // 创建 Crimson Route 风格的独立 D3D11 设备与 GPU 提交器。
    // Create the Crimson Route-style independent D3D11 device and GPU submitter.
    // 绘制不再经过 Direct2D/DirectWrite：gfx 绘制目标把界面折成实例，GpuDraw11 直接提交到合成交换链。
    // Drawing no longer goes through Direct2D/DirectWrite: the gfx drawing target folds the UI into instances that
    // GpuDraw11 submits straight to the composition swap chain.
    bool InitializeDevice() {
        ReleaseDeviceOnly();
        constexpr std::array<D3D_FEATURE_LEVEL, 3> levels{
            D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL selected{};
        const HRESULT result = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels.data(), static_cast<UINT>(levels.size()), D3D11_SDK_VERSION,
            &d3d11Device, &selected, &d3d11Context);
        if (FAILED(result)) return false;
        // 提交器与合成交换链共用同一 D3D11 设备，图集与实例缓冲区都在这里创建。
        // The submitter shares the D3D11 device with the composition swap chain; the atlas and instance buffer live here.
        if (!gpuDraw.Initialize(d3d11Device.Get())) {
            ReleaseDeviceOnly();
            return false;
        }
        // 门面只接收模块句柄：绘制目标与字体栈改为每帧由本文件接到合成批次上。
        // The facade only takes the module handle: the drawing target and font stack are attached per frame here.
        if (!OverlayRenderer::Instance().Initialize(module)) {
            ReleaseDeviceOnly();
            return false;
        }
        return true;
    }

    // 创建合成交换链并挂到视觉上，取代旧的 DComp surface。
    // Create the composition swap chain and attach it to the visual, replacing the old DComp surface.
    bool CreateSurface(UINT requestedWidth, UINT requestedHeight) {
        if (!compositionDevice || !compositionVisual || !d3d11Device ||
            requestedWidth == 0 || requestedHeight == 0)
            return false;
        ComPtr<IDXGIDevice> dxgiDevice;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        HRESULT result = d3d11Device.As(&dxgiDevice);
        if (SUCCEEDED(result)) result = dxgiDevice->GetAdapter(&adapter);
        if (SUCCEEDED(result)) result = adapter->GetParent(IID_PPV_ARGS(&factory));
        if (FAILED(result) || !factory) return false;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = requestedWidth;
        desc.Height = requestedHeight;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
        ComPtr<IDXGISwapChain1> chain;
        result = factory->CreateSwapChainForComposition(d3d11Device.Get(), &desc, nullptr, &chain);
        // 显式标注合成链的颜色空间：BGRA8 即 SDR sRGB。以前没有这一步，标注取决于驱动与 DWM 的默认值，
        // 与 hooked 路径各自选定的颜色空间没有一致性保证。
        // Tag the composition chain's colour space explicitly: BGRA8 means SDR sRGB. Without this step the tag
        // depended on the driver and DWM defaults, with no consistency guarantee against the hooked paths.
        if (SUCCEEDED(result)) {
            compositionColorSpace = PickCompositionColorSpace(desc.Format);
            ComPtr<IDXGISwapChain3> chain3;
            if (SUCCEEDED(chain.As(&chain3)) && chain3) {
                if (FAILED(chain3->SetColorSpace1(compositionColorSpace.value))) result = E_FAIL;
            }
        }
        if (SUCCEEDED(result)) result = compositionVisual->SetContent(chain.Get());
        if (SUCCEEDED(result)) result = compositionDevice->Commit();
        if (FAILED(result)) return false;
        compositionSwapChain = std::move(chain);
        width = requestedWidth;
        height = requestedHeight;
        surfaceHasContent = false;
        clearAfterResize = true;
        return true;
    }

    // 初始化宿主窗口、独立设备、合成设备和视觉树。
    // Initialize the host window, independent devices, composition device and visual tree.
    bool Create(HWND gameWindow, UINT requestedWidth, UINT requestedHeight) {
        ReleaseGraphics();
        if (!EnsureWindow(gameWindow, static_cast<int>(requestedWidth),
                          static_cast<int>(requestedHeight))) {
            return false;
        }
        if (!InitializeDevice()) return false;
        // 合成设备不再需要 D2D 渲染设备：窗口合成只消费 DXGI 交换链。
        // The composition device no longer needs a D2D rendering device: window composition consumes only the DXGI swap chain.
        HRESULT result = DCompositionCreateDevice2(
            nullptr, __uuidof(IDCompositionDesktopDevice),
            reinterpret_cast<void**>(compositionDevice.GetAddressOf()));
        if (SUCCEEDED(result)) {
            result = compositionDevice->CreateTargetForHwnd(window, TRUE,
                                                            &compositionTarget);
        }
        if (SUCCEEDED(result)) result = compositionDevice->CreateVisual(&compositionVisual);
        if (SUCCEEDED(result)) result = compositionTarget->SetRoot(compositionVisual.Get());
        if (FAILED(result) || !CreateSurface(requestedWidth, requestedHeight)) {
            ReleaseDeviceOnly();
            return false;
        }
        ++generation;
        if (generation == 0) ++generation;
        published.generation.store(generation, std::memory_order_release);
        published.gameWindow.store(gameWindow, std::memory_order_release);
        published.width.store(width, std::memory_order_release);
        published.height.store(height, std::memory_order_release);
        return true;
    }

    bool DrawLayers(UINT requestedWidth, UINT requestedHeight) {
        __try {
            // 回调写入记录式绘制目标；实例批次由后面的 GPU 提交统一画出。
            // The callback writes into the recording drawing target; the instance batch is drawn by the GPU submit below.
            if (render) render(&drawingTarget, static_cast<float>(requestedWidth),
                               static_cast<float>(requestedHeight));
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    bool EnsureNativeHudChain(UINT requestedWidth, UINT requestedHeight) {
        if (hudSwapChain && nativeHud.GetWidth() == requestedWidth && nativeHud.GetHeight() == requestedHeight &&
            !nativeHud.IsGpuSubmitFailed()) return true;
        if (hudSwapChain) {
            if (!nativeHud.TryReleaseGpuResourcesWithoutWait()) return false;
            hudSwapChain.Reset();
        }
        if (hudDevice && FAILED(hudDevice->GetDeviceRemovedReason())) {
            hudQueue.Reset();
            hudDevice.Reset();
        }
        if (!hudDevice && FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&hudDevice))))
            return false;
        if (!hudQueue) {
            D3D12_COMMAND_QUEUE_DESC desc{};
            desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            if (FAILED(hudDevice->CreateCommandQueue(&desc, IID_PPV_ARGS(&hudQueue)))) return false;
        }
        if (FAILED(rendering::NativeComposition::CreateSwapChain(hudQueue.Get(), requestedWidth,
                                                                 requestedHeight, &hudSwapChain))) return false;
        hudQueue->AddRef();
        if (!nativeHud.BindD3D12(hudSwapChain.Get(), hudQueue.Get(), DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, true)) {
            hudSwapChain.Reset();
            return false;
        }
        nativeHudVisible = false;
        return true;
    }

    bool RenderNativeHud(UINT requestedWidth, UINT requestedHeight) {
        const auto now = GetTickCount64();
        if (now < nextNativeHudAttempt) return false;
        if (!EnsureNativeHudChain(requestedWidth, requestedHeight)) {
            nextNativeHudAttempt = now + 500;
            return false;
        }
        if (!nativeHud.SubmitNativeHud(hudSwapChain.Get(), hudQueue.Get(), true)) {
            nextNativeHudAttempt = now + 500;
            return false;
        }
        const HRESULT presented = hudSwapChain->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
        if (presented == DXGI_ERROR_WAS_STILL_DRAWING) return nativeHudVisible;
        if (FAILED(presented)) return false;
        if (!nativeHudVisible) {
            // 保留同一透明窗口和视觉对象，确认原生帧就绪后才更新内容。
            // Keep the same transparent window and visual. Update its content after the native frame is ready.
            if (FAILED(compositionVisual->SetContent(hudSwapChain.Get())) || FAILED(compositionDevice->Commit()))
                return false;
            nativeHudVisible = true;
        }
        return true;
    }

    bool Render(HWND gameWindow, UINT requestedWidth, UINT requestedHeight) {
        const bool sizeChanged = width != requestedWidth || height != requestedHeight;
        if (!EnsureWindow(gameWindow, static_cast<int>(requestedWidth),
                          static_cast<int>(requestedHeight))) {
            return false;
        }
        if ((sizeChanged || !compositionSwapChain) &&
            !CreateSurface(requestedWidth, requestedHeight)) {
            ReleaseDeviceOnly();
            return false;
        }
        published.gameWindow.store(gameWindow, std::memory_order_release);
        const bool shouldDraw = prepare && prepare(gameWindow);
        if (sizeChanged) nativeHudVisible = false;
        if (shouldDraw && nativeHudOnlyFrame && RenderNativeHud(requestedWidth, requestedHeight)) return true;
        if (nativeHudVisible) {
            if (FAILED(compositionVisual->SetContent(compositionSwapChain.Get()))) return false;
            nativeHudVisible = false;
            clearAfterResize = true;
        }
        if (!shouldDraw && !surfaceHasContent && !clearAfterResize) return true;
        // 每帧取合成交换链的后台缓冲，gfx 批次与 GpuDraw11 只在这一次提交里画完。
        // Acquire the composition swap-chain back buffer per frame; the gfx batch and GpuDraw11 finish in one submit.
        ID3D11Texture2D* backBuffer = nullptr;
        if (FAILED(compositionSwapChain->GetBuffer(0, IID_PPV_ARGS(&backBuffer))) || !backBuffer) {
            ReleaseDeviceOnly();
            return false;
        }
        ID3D11RenderTargetView* target = nullptr;
        if (FAILED(d3d11Device->CreateRenderTargetView(backBuffer, nullptr, &target)) || !target) {
            backBuffer->Release();
            ReleaseDeviceOnly();
            return false;
        }
        bool painted = true;
        // 未绘制帧也要提交透明清屏，避免关闭菜单后残留上一帧。
        // A frame without drawing still presents a transparent clear so no stale menu frame survives closing.
        constexpr float transparent[4]{0.0f, 0.0f, 0.0f, 0.0f};
        d3d11Context->ClearRenderTargetView(target, transparent);
        if (shouldDraw) {
            // 绘制目标与字体栈每帧重新绑定；批次在提交前后只属于本帧。
            // The drawing target and font stack are rebound per frame; the batch belongs to this frame only.
            // 本帧持有字体栈引用：语言切换或字体重载淘汰缓存时，本帧正在绘制的栈仍然有效。
            // This frame holds a font-stack reference, so a language switch or font reload evicting the cache entry
            // cannot free the stack this frame is drawing with.
            const auto fonts = FontStackCache::Instance().Get(
                I18nManager::Instance().GetActiveLanguage());
            batch.Begin(nullptr);
            drawingTarget.Attach(&batch, fonts.get(), requestedWidth, requestedHeight);
            cr_output::PublishDcompTarget(&drawingTarget, window, generation);
            painted = DrawLayers(requestedWidth, requestedHeight);
            cr_output::ClearDcompTarget();
            drawingTarget.Detach();
            if (!painted) {
                d3d11Context->OMSetRenderTargets(0, nullptr, nullptr);
                target->Release();
                backBuffer->Release();
                return false;
            }
            // 提交前按选定颜色空间做且只做一次换算：线性 scRGB 按 SDR 白点缩放，sRGB 与 PQ 保持原值。
            // Exactly one conversion at submit, chosen by the tagged colour space: linear scRGB scales by the
            // SDR white point, while sRGB and PQ keep their values.
            const float white = compositionColorSpace.linearScRgb ? kCompositionSdrWhiteNits : 0.0f;
            if (!gpuDraw.Record(d3d11Context.Get(), target, requestedWidth, requestedHeight, batch, white)) {
                d3d11Context->OMSetRenderTargets(0, nullptr, nullptr);
                target->Release();
                backBuffer->Release();
                ReleaseDeviceOnly();
                return false;
            }
        }
        // 解绑渲染目标，避免立即上下文继续间接引用后台缓冲。
        // Unbind the render target so the immediate context no longer references the back buffer indirectly.
        d3d11Context->OMSetRenderTargets(0, nullptr, nullptr);
        target->Release();
        backBuffer->Release();
        const HRESULT presented = compositionSwapChain->Present(1, 0);
        // 呈现失败时丢弃整代设备，由下一次 Tick 重建；卡帧状态不算错误。
        // Drop the whole device generation on a failed present and let the next tick rebuild; an occluded frame is not an error.
        if (FAILED(presented) && presented != DXGI_STATUS_OCCLUDED) {
            ReleaseDeviceOnly();
            return false;
        }
        surfaceHasContent = shouldDraw;
        clearAfterResize = false;
        return true;
    }

    // 释放 DComp 图形对象、宿主窗口和已发布的游戏窗口。
    // Release DComp graphics objects, the host window and the published game-window state.
    void Release() {
        published.gameWindow.store(nullptr, std::memory_order_release);
        game = nullptr;
        ReleaseGraphics();
        ReleaseWindow();
    }
};

DcompBackend::DcompBackend() : m_impl(std::make_unique<Impl>()) {}

DcompBackend::~DcompBackend() {
    Release();
}

bool DcompBackend::Create(HWND game, UINT width, UINT height) {
    if (!m_impl->Create(game, width, height)) return false;
    m_impl->game = game;
    return true;
}

void DcompBackend::Configure(HMODULE module, std::function<bool(HWND)> prepare,
                             hook::PresentRenderCallback render) {
    m_impl->module = module;
    m_impl->prepare = std::move(prepare);
    m_impl->render = std::move(render);
}

DWORD DcompBackend::WaitForWorkerEvents(DWORD count, const HANDLE* events, DWORD timeoutMs) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    DWORD remaining = timeoutMs;
    for (;;) {
        const DWORD result = MsgWaitForMultipleObjectsEx(
            count, events, remaining, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (result != WAIT_OBJECT_0 + count) return result;

        // PeekMessage 也派发跨线程同步消息，限制每批数量以便及时检查停止事件。
        // PeekMessage also dispatches synchronous cross-thread sends. Bound each batch to check stop events promptly.
        MSG message{};
        for (unsigned i = 0; i < 32 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        const ULONGLONG now = GetTickCount64();
        if (now >= deadline) return WaitForMultipleObjects(count, events, FALSE, 0);
        remaining = static_cast<DWORD>(deadline - now);
    }
}

void DcompBackend::Tick() {
    static const bool allowDiscovery = IsGameExecutable();
    Tick(hook::DxgiPresentHookEngine::Instance().GetCapturedGameWindow(), allowDiscovery);
}

void DcompBackend::Tick(HWND captured, bool allowDiscovery) {
    auto& impl = *m_impl;
    const ULONGLONG now = GetTickCount64();
    if (impl.window && (!IsWindow(impl.window) || GetParent(impl.window) != impl.game)) {
        impl.Release();
    }
    HWND selected = impl.game;
    if (RectVisible(captured)) {
        selected = captured;
    } else if (!RectVisible(selected)) {
        impl.published.gameWindow.store(nullptr, std::memory_order_release);
        if (!allowDiscovery || IsIconic(selected) || IsIconic(captured) || now < impl.nextDiscovery)
            return;
        impl.nextDiscovery = now + 250;
        GameWindowSearch search;
        EnumWindows(InspectGameWindow, reinterpret_cast<LPARAM>(&search));
        selected = search.best;
        if (!selected) return;
    }
    if (impl.game != selected) {
        impl.Release();
        impl.game = selected;
        impl.retryAfter = 0;
    }
    if (now < impl.retryAfter) return;
    RECT client{};
    if (!GetClientRect(impl.game, &client) || client.right <= 0 || client.bottom <= 0)
        return;
    if (!impl.compositionDevice) {
        if (!Create(impl.game, static_cast<UINT>(client.right),
                         static_cast<UINT>(client.bottom))) {
            impl.retryAfter = now + 1000;
            return;
        }
    }
    if (!impl.Render(impl.game, static_cast<UINT>(client.right),
                     static_cast<UINT>(client.bottom))) {
        impl.published.gameWindow.store(nullptr, std::memory_order_release);
        impl.retryAfter = now + 250;
    }
}

void DcompBackend::Release() {
    m_impl->Release();
}

HWND DcompBackend::GameWindow() const noexcept {
    return m_impl->published.gameWindow.load(std::memory_order_acquire);
}

} // namespace cmm
