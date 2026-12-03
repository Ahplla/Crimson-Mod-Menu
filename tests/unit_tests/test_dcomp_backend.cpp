#include "overlay/cmm_dcomp_backend.h"
#include <cstdio>

namespace cmm {
struct DcompBackendTestAccess {
    static bool Verify(HWND parent) {
        DcompBackend backend;
        backend.Configure(GetModuleHandleW(nullptr), {}, {});
        struct Cleanup { DcompBackend& backend; ~Cleanup() { backend.Release(); } } cleanup{backend};
        if (!backend.Create(parent, 64, 48)) return false;
        if (GetParent(backend.m_window) != parent || IsWindowEnabled(backend.m_window)) return false;
        backend.m_target->BeginDraw();
        backend.m_target->Clear(D2D1::ColorF(1.0f, 0.0f, 0.0f, 0.5f));
        if (FAILED(backend.m_target->EndDraw())) return false;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> source, staging;
        if (FAILED(backend.m_swapChain->GetBuffer(0, IID_PPV_ARGS(&source)))) return false;
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        desc.Usage = D3D11_USAGE_STAGING; desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ; desc.MiscFlags = 0;
        if (FAILED(backend.m_device->CreateTexture2D(&desc, nullptr, &staging))) return false;
        backend.m_context->CopyResource(staging.Get(), source.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(backend.m_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        const auto* pixel = static_cast<const unsigned char*>(mapped.pData);
        const bool correct = pixel[0] == 0 && pixel[1] == 0 && pixel[2] >= 127 && pixel[2] <= 128 && pixel[3] >= 127 && pixel[3] <= 128;
        backend.m_context->Unmap(staging.Get(), 0);
        if (!correct || FAILED(backend.m_swapChain->Present(0, 0))) return false;
        // 模拟模组保留旧目标，尺寸变化仍可重建；整个测试窗口始终隐藏。
        // Simulate a mod retaining the old target while resizing; the test window stays hidden throughout.
        auto retained = backend.m_target;
        if (!backend.Create(parent, 96, 72) || backend.m_target.Get() == retained.Get()) return false;
        return backend.m_width == 96 && backend.m_height == 72;
    }
};
}

int TestDcompBackend() {
    HWND parent = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 96, 72, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!parent) return 1;
    const bool result = cmm::DcompBackendTestAccess::Verify(parent);
    DestroyWindow(parent);
    std::printf("[%s] TestDcompBackend\n", result ? "PASS" : "FAIL");
    return result ? 0 : 1;
}
