#pragma once
#include "hook/cmm_present_backend.h"
#include <dcomp.h>
#include <wrl/client.h>
#include <functional>

namespace cmm {
// 后备渲染只在宿主工作线程创建与释放窗口，复用统一菜单和模组图层回调。
// The fallback creates and destroys its window on the host worker and reuses shared menu and mod layer callbacks.
class DcompBackend {
#ifdef CMM_UNIT_TESTS
    friend struct DcompBackendTestAccess;
#endif
public:
    void Configure(HMODULE module, std::function<bool(HWND)> prepare, hook::PresentRenderCallback render);
    void Tick();
    void Release();
    HWND GameWindow() const { return m_game; }
private:
    bool Create(HWND game, UINT width, UINT height);
    void ReleaseGraphics();
    HMODULE m_module = nullptr;
    HWND m_game = nullptr, m_window = nullptr;
    bool m_classOwned = false, m_content = false;
    UINT m_width = 0, m_height = 0;
    ULONGLONG m_nextDiscovery = 0, m_retry = 0;
    std::function<bool(HWND)> m_prepare;
    hook::PresentRenderCallback m_render;
    Microsoft::WRL::ComPtr<ID3D11Device> m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_context;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> m_swapChain;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_factory;
    Microsoft::WRL::ComPtr<ID2D1RenderTarget> m_target;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_write;
    Microsoft::WRL::ComPtr<IDCompositionDevice> m_composition;
    Microsoft::WRL::ComPtr<IDCompositionTarget> m_compositionTarget;
    Microsoft::WRL::ComPtr<IDCompositionVisual> m_visual;
};
}
