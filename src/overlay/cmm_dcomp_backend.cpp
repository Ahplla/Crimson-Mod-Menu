#include "cmm_dcomp_backend.h"
#include "cmm_overlay_renderer.h"
#include "cmm_overlay_input.h"
#include "../core/cmm_log.h"
#include <d3d11.h>
#include <dxgi1_2.h>

namespace cmm {
namespace {
constexpr wchar_t kClass[] = L"CrimsonModMenu.Composition";
LRESULT CALLBACK OverlayProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, wparam, lparam);
}
HWND FindGameWindow() {
    struct Candidate { HWND window = nullptr; long long area = 0; } candidate;
    EnumWindows([](HWND window, LPARAM parameter) -> BOOL {
        DWORD process = 0;
        GetWindowThreadProcessId(window, &process);
        if (process != GetCurrentProcessId() || !IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
        RECT rect{};
        if (!GetClientRect(window, &rect)) return TRUE;
        const auto area = static_cast<long long>(rect.right) * rect.bottom;
        auto& best = *reinterpret_cast<Candidate*>(parameter);
        if (area > best.area) best = {window, area};
        return TRUE;
    }, reinterpret_cast<LPARAM>(&candidate));
    return candidate.window;
}
}

void DcompBackend::Configure(HMODULE module, std::function<bool(HWND)> prepare, hook::PresentRenderCallback render) {
    m_module = module; m_prepare = std::move(prepare); m_render = std::move(render);
}

void DcompBackend::ReleaseGraphics() {
    if (m_target) OverlayRenderer::Instance().Release();
    if (m_compositionTarget) m_compositionTarget->SetRoot(nullptr);
    if (m_composition) m_composition->Commit();
    m_target.Reset(); m_visual.Reset(); m_compositionTarget.Reset(); m_composition.Reset();
    m_swapChain.Reset(); m_factory.Reset(); m_write.Reset(); m_context.Reset(); m_device.Reset();
    m_width = m_height = 0; m_content = false;
}

void DcompBackend::Release() {
    ReleaseGraphics();
    if (m_window) DestroyWindow(m_window);
    m_window = m_game = nullptr;
    if (m_classOwned) UnregisterClassW(kClass, m_module);
    m_classOwned = false;
}

bool DcompBackend::Create(HWND game, UINT width, UINT height) {
    ReleaseGraphics();
    if (m_window && (!IsWindow(m_window) || GetParent(m_window) != game)) {
        DestroyWindow(m_window); m_window = nullptr;
    }
    if (!m_window) {
        WNDCLASSW cls{};
        cls.lpfnWndProc = OverlayProcedure; cls.hInstance = m_module; cls.lpszClassName = kClass;
        if (RegisterClassW(&cls)) m_classOwned = true;
        else {
            WNDCLASSW existing{};
            if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS || !GetClassInfoW(m_module, kClass, &existing) ||
                existing.lpfnWndProc != OverlayProcedure) return false;
        }
        // 独立透明子窗口不抢焦点、不命中鼠标，输入继续由游戏窗口的隔离路径处理。
        // The transparent child neither takes focus nor receives mouse hits; the game window retains the input isolation path.
        m_window = CreateWindowExW(WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_NOPARENTNOTIFY | WS_EX_NOREDIRECTIONBITMAP,
            kClass, L"", WS_CHILD | WS_DISABLED, 0, 0, width, height, game, nullptr, m_module, nullptr);
        if (!m_window) return false;
    }
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr, 0, D3D11_SDK_VERSION, &m_device, nullptr, &m_context);
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (SUCCEEDED(hr)) hr = m_device.As(&dxgi);
    if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width; desc.Height = height; desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1; desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL; desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    if (SUCCEEDED(hr)) hr = factory->CreateSwapChainForComposition(m_device.Get(), &desc, nullptr, &m_swapChain);
    if (SUCCEEDED(hr)) hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_factory.GetAddressOf());
    Microsoft::WRL::ComPtr<IDXGISurface> surface;
    if (SUCCEEDED(hr)) hr = m_swapChain->GetBuffer(0, IID_PPV_ARGS(&surface));
    const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_HARDWARE,
        D2D1::PixelFormat(desc.Format, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
    if (SUCCEEDED(hr)) hr = m_factory->CreateDxgiSurfaceRenderTarget(surface.Get(), properties, &m_target);
    if (SUCCEEDED(hr)) hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
        reinterpret_cast<IUnknown**>(m_write.GetAddressOf()));
    if (SUCCEEDED(hr)) hr = DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&m_composition));
    if (SUCCEEDED(hr)) hr = m_composition->CreateTargetForHwnd(m_window, TRUE, &m_compositionTarget);
    if (SUCCEEDED(hr)) hr = m_composition->CreateVisual(&m_visual);
    if (SUCCEEDED(hr)) hr = m_visual->SetContent(m_swapChain.Get());
    if (SUCCEEDED(hr)) hr = m_compositionTarget->SetRoot(m_visual.Get());
    if (SUCCEEDED(hr)) hr = m_composition->Commit();
    if (SUCCEEDED(hr) && !OverlayRenderer::Instance().Initialize(m_target.Get(), m_write.Get(), m_module)) hr = E_FAIL;
    if (FAILED(hr)) {
        LogWarn("DirectComposition initialization failed: 0x%08lx", hr);
        ReleaseGraphics(); return false;
    }
    m_width = width; m_height = height;
    SetWindowPos(m_window, HWND_TOP, 0, 0, width, height, SWP_NOACTIVATE);
    LogInfo("DirectComposition ready: %u x %u", width, height);
    return true;
}

void DcompBackend::Tick() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
    const auto now = GetTickCount64();
    if ((!m_game || !IsWindow(m_game)) && now >= m_nextDiscovery) {
        m_nextDiscovery = now + 500;
        m_game = FindGameWindow();
    }
    if (!m_game || !IsWindow(m_game) || !m_prepare || !m_render) {
        OverlayInput::Instance().SetMenuOpen(false);
        return;
    }
    RECT rect{};
    const bool visible = IsWindowVisible(m_game) && !IsIconic(m_game) &&
        GetClientRect(m_game, &rect) && rect.right > 0 && rect.bottom > 0;
    if (!visible) {
        if (m_window && m_content) ShowWindow(m_window, SW_HIDE);
        m_content = false;
        OverlayInput::Instance().SetMenuOpen(false);
        return;
    }
    if ((!m_target || !IsWindow(m_window) || GetParent(m_window) != m_game ||
         UINT(rect.right) != m_width || UINT(rect.bottom) != m_height) && now >= m_retry) {
        // 尺寸变化重建独立交换链，模组持有旧 D2D 目标引用时也不会阻塞 ResizeBuffers。
        // Recreate the independent swap chain on resize, avoiding ResizeBuffers failure while mods retain an old D2D target.
        if (!Create(m_game, rect.right, rect.bottom)) {
            ShowWindow(m_window, SW_HIDE);
            OverlayInput::Instance().SetMenuOpen(false);
            m_retry = now + 2000;
            return;
        }
    }
    if (!m_target) return;
    // 可显示的目标准备好后才消费打开请求，失败时不会锁住看不到菜单的游戏输入。
    // Consume open requests only after a drawable target exists so failures cannot lock game input behind an invisible menu.
    if (!m_prepare(m_game)) {
        if (m_content) ShowWindow(m_window, SW_HIDE);
        m_content = false;
        return;
    }
    m_target->BeginDraw();
    m_target->SetTransform(D2D1::Matrix3x2F::Identity());
    m_target->Clear(D2D1::ColorF(0, 0.0f));
    m_render(m_target.Get(), float(m_width), float(m_height));
    HRESULT hr = m_target->EndDraw();
    if (SUCCEEDED(hr)) hr = m_swapChain->Present(0, 0);
    if (FAILED(hr)) {
        OverlayInput::Instance().SetMenuOpen(false);
        ShowWindow(m_window, SW_HIDE); ReleaseGraphics(); m_retry = now + 2000; return;
    }
    if (!m_content) ShowWindow(m_window, SW_SHOWNOACTIVATE);
    m_content = true;
}
}
