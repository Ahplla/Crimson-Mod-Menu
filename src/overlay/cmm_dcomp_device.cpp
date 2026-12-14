#include "cmm_dcomp_device.h"

#include "cmm_dcomp_render_target.h"
#include "cmm_overlay_trace.h"
#include "cmm_overlay_input.h"
#include "cmm_overlay_renderer.h"
#include "hook/cmm_dxgi_present_hook.h"

#include <d2d1_1.h>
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
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2dDevice;
    ComPtr<ID2D1DeviceContext> d2dContext;
    ComPtr<IDWriteFactory> writeFactory;
    ComPtr<IDCompositionDesktopDevice> compositionDevice;
    ComPtr<IDCompositionTarget> compositionTarget;
    ComPtr<IDCompositionVisual2> compositionVisual;
    ComPtr<IDCompositionSurface> compositionSurface;
    ComPtr<ID2D1Bitmap1> frameBitmap;
    bool surfaceHasContent = false;
    bool clearAfterResize = false;

    // 释放全部 DComp 与 D2D 图形对象。
    // Release all DComp and D2D graphics objects.
    void ReleaseGraphics() {
        ReleaseDeviceOnly();
        width = 0;
        height = 0;
    }

    // 按 CR 的后端销毁顺序释放 DComp、D2D 与 D3D11 设备。
    // Release DComp, D2D and D3D11 devices in the Crimson Route backend teardown order.
    void ReleaseDeviceOnly() {
        published.gameWindow.store(nullptr, std::memory_order_release);
        cr_output::ClearDcompTarget();
        if (d2dContext) {
            OverlayRenderer::Instance().Release();
            d2dContext->SetTarget(nullptr);
        }
        frameBitmap.Reset();
        ReleaseOverlayCom(compositionSurface.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(compositionVisual.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(compositionTarget.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(compositionDevice.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(d2dContext.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(d2dDevice.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(d2dFactory.ReleaseAndGetAddressOf());
        ReleaseOverlayCom(writeFactory.ReleaseAndGetAddressOf());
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

    // 创建 Crimson Route 风格的独立 D3D11、D2D 和 DWrite 设备。
    // Create the Crimson Route-style independent D3D11, D2D and DWrite devices.
    bool InitializeDevice() {
        ReleaseDeviceOnly();
        constexpr std::array<D3D_FEATURE_LEVEL, 3> levels{
            D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0};
        D3D_FEATURE_LEVEL selected{};
        HRESULT result = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            levels.data(), static_cast<UINT>(levels.size()), D3D11_SDK_VERSION,
            &d3d11Device, &selected, &d3d11Context);
        if (FAILED(result)) return false;
        ComPtr<IDXGIDevice> dxgiDevice;
        result = d3d11Device.As(&dxgiDevice);
        if (SUCCEEDED(result)) {
            ID2D1Factory* factory = nullptr;
            result = D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &factory);
            if (SUCCEEDED(result)) {
                result = factory->QueryInterface(IID_PPV_ARGS(d2dFactory.GetAddressOf()));
                factory->Release();
            }
        }
        if (SUCCEEDED(result)) result = d2dFactory->CreateDevice(dxgiDevice.Get(), &d2dDevice);
        if (SUCCEEDED(result)) {
            result = d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                                    &d2dContext);
        }
        if (SUCCEEDED(result)) {
            result = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                         reinterpret_cast<IUnknown**>(writeFactory.GetAddressOf()));
        }
        if (FAILED(result)) {
            ReleaseDeviceOnly();
            return false;
        }
        d2dContext->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        d2dContext->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return OverlayRenderer::Instance().Initialize(d2dContext.Get(), writeFactory.Get(), module);
    }

    // 创建并提交透明 DComp surface。
    // Create and commit the transparent DComp surface.
    bool CreateSurface(UINT requestedWidth, UINT requestedHeight) {
        if (!compositionDevice || !compositionVisual || requestedWidth == 0 || requestedHeight == 0)
            return false;
        ComPtr<IDCompositionSurface> surface;
        HRESULT result = compositionDevice->CreateSurface(
            requestedWidth, requestedHeight, DXGI_FORMAT_B8G8R8A8_UNORM,
            DXGI_ALPHA_MODE_PREMULTIPLIED, &surface);
        ComPtr<ID2D1Bitmap1> bitmap;
        const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (SUCCEEDED(result)) result = d2dContext->CreateBitmap(
            D2D1::SizeU(requestedWidth, requestedHeight), nullptr, 0, properties, &bitmap);
        if (SUCCEEDED(result)) result = compositionVisual->SetContent(surface.Get());
        if (SUCCEEDED(result)) result = compositionDevice->Commit();
        if (FAILED(result)) return false;
        ReleaseOverlayCom(compositionSurface.ReleaseAndGetAddressOf());
        compositionSurface = std::move(surface);
        frameBitmap = std::move(bitmap);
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
        HRESULT result = DCompositionCreateDevice2(
            d2dDevice.Get(), __uuidof(IDCompositionDesktopDevice),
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
            if (render) render(d2dContext.Get(), static_cast<float>(requestedWidth),
                               static_cast<float>(requestedHeight));
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            trace::Exception("dcomp_draw");
            return false;
        }
    }

    bool Render(HWND gameWindow, UINT requestedWidth, UINT requestedHeight) {
        const bool sizeChanged = width != requestedWidth || height != requestedHeight;
        if (!EnsureWindow(gameWindow, static_cast<int>(requestedWidth),
                          static_cast<int>(requestedHeight))) {
            return false;
        }
        if ((sizeChanged || !compositionSurface) &&
            !CreateSurface(requestedWidth, requestedHeight)) {
            ReleaseDeviceOnly();
            return false;
        }
        published.gameWindow.store(gameWindow, std::memory_order_release);
        const bool shouldDraw = prepare && prepare(gameWindow);
        const auto attempt = trace::pending.load();
        if (!shouldDraw && !surfaceHasContent && !clearAfterResize) return true;
        HRESULT result = S_OK;
        if (shouldDraw) {
            // 菜单与模组共享设备生命周期内稳定的目标，临时表面的偏移只作用于最终拷贝。
            // Menu and mods share one target for the device lifetime. Only the final copy uses the surface offset.
            d2dContext->SetTarget(frameBitmap.Get());
            d2dContext->BeginDraw();
            d2dContext->SetTransform(D2D1::Matrix3x2F::Identity());
            d2dContext->Clear(D2D1::ColorF(0, 0, 0, 0));
            cr_output::PublishDcompTarget(d2dContext.Get(), writeFactory.Get(), window, generation);
            const bool painted = DrawLayers(requestedWidth, requestedHeight);
            cr_output::ClearDcompTarget();
            result = d2dContext->EndDraw();
            d2dContext->SetTarget(nullptr);
            if (FAILED(result)) {
                trace::Failed("dcomp_draw", result);
                ReleaseDeviceOnly();
                return false;
            }
            if (!painted) return false;
        }
        ComPtr<ID2D1DeviceContext> updateContext;
        POINT offset{};
        result = compositionSurface->BeginDraw(nullptr, IID_PPV_ARGS(&updateContext), &offset);
        if (FAILED(result)) {
            trace::Failed("dcomp_begin_surface", result);
            ReleaseDeviceOnly();
            return false;
        }
        updateContext->SetTransform(D2D1::Matrix3x2F::Identity());
        updateContext->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
        if (shouldDraw) {
            const auto destination = D2D1::Point2F(static_cast<float>(offset.x), static_cast<float>(offset.y));
            updateContext->DrawImage(frameBitmap.Get(), &destination, nullptr,
                                     D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, D2D1_COMPOSITE_MODE_SOURCE_COPY);
        } else {
            updateContext->Clear(D2D1::ColorF(0, 0, 0, 0));
        }
        result = compositionSurface->EndDraw();
        if (FAILED(result)) {
            trace::Failed("dcomp_end_surface", result);
            ReleaseDeviceOnly();
            return false;
        }
        result = compositionDevice->Commit();
        if (FAILED(result)) {
            trace::Failed("dcomp_commit", result);
            ReleaseDeviceOnly();
            return false;
        }
        if (shouldDraw) trace::Submitted(attempt, true, "dcomp_commit");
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
