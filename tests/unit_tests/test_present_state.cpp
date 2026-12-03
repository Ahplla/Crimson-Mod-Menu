#include "overlay/hook/cmm_present_backend.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <cstring>

#define STATE_CHECK(value) do { if (!(value)) { std::printf("[FAIL] PresentState:%d: %s\n", __LINE__, #value); return 1; } } while (false)

static int CheckPresentD3D11State(UINT deviceFlags) {
    using Microsoft::WRL::ComPtr;
    const HWND window = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 48,
        nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    STATE_CHECK(window);
    struct WindowScope { HWND window; ~WindowScope() { DestroyWindow(window); } } scope{window};
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc.Width = 64;
    desc.BufferDesc.Height = 48;
    desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 1;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain> chain;
    STATE_CHECK(SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, deviceFlags, nullptr, 0,
        D3D11_SDK_VERSION, &desc, &chain, &device, nullptr, &context)));
    ComPtr<ID3D11Texture2D> buffer;
    ComPtr<ID3D11RenderTargetView> target;
    STATE_CHECK(SUCCEEDED(chain->GetBuffer(0, IID_PPV_ARGS(&buffer))));
    STATE_CHECK(SUCCEEDED(device->CreateRenderTargetView(buffer.Get(), nullptr, &target)));
    const float black[4]{};
    context->ClearRenderTargetView(target.Get(), black);

    // 游戏遗留的几何着色器丢弃全部图元；菜单仍须绘制，结束后游戏状态必须完整恢复。
    // The game's leftover geometry shader discards every primitive; the menu must still draw and restore the game state afterwards.
    constexpr char source[] = "struct V { float4 p : SV_Position; }; [maxvertexcount(3)] void main(triangle V p[3], inout TriangleStream<V> s) {}";
    ComPtr<ID3DBlob> shader;
    STATE_CHECK(SUCCEEDED(D3DCompile(source, sizeof(source) - 1, nullptr, nullptr, nullptr, "main", "gs_5_0", 0, 0, &shader, nullptr)));
    ComPtr<ID3D11GeometryShader> geometry;
    STATE_CHECK(SUCCEEDED(device->CreateGeometryShader(shader->GetBufferPointer(), shader->GetBufferSize(), nullptr, &geometry)));
    context->GSSetShader(geometry.Get(), nullptr, 0);
    context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    const D3D11_VIEWPORT viewport{3, 5, 23, 17, 0.2f, 0.8f};
    context->RSSetViewports(1, &viewport);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
    const float factors[4]{0.1f, 0.2f, 0.3f, 0.4f};
    context->OMSetBlendState(nullptr, factors, 0x13579bdf);

    cmm::hook::PresentBackend backend;
    STATE_CHECK(backend.BindD3D11(chain.Get(), DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, false));
    for (int frame = 0; frame < 2; ++frame) {
        const auto result = backend.RenderAndSubmit(chain.Get(), nullptr, GetModuleHandleW(nullptr),
            [](ID2D1RenderTarget* dc, float, float) { dc->Clear(D2D1::ColorF(1, 0, 0, 1)); return true; });
        STATE_CHECK(result.submitted);
        ComPtr<ID3D11GeometryShader> restoredGeometry;
        context->GSGetShader(&restoredGeometry, nullptr, nullptr);
        STATE_CHECK(restoredGeometry.Get() == geometry.Get());
        ComPtr<ID3D11RenderTargetView> restoredTarget;
        context->OMGetRenderTargets(1, &restoredTarget, nullptr);
        STATE_CHECK(restoredTarget.Get() == target.Get());
        D3D11_VIEWPORT restoredViewport{};
        UINT count = 1;
        context->RSGetViewports(&count, &restoredViewport);
        STATE_CHECK(count == 1 && std::memcmp(&viewport, &restoredViewport, sizeof(viewport)) == 0);
        D3D11_PRIMITIVE_TOPOLOGY topology{};
        context->IAGetPrimitiveTopology(&topology);
        STATE_CHECK(topology == D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
        float restoredFactors[4]{};
        UINT mask = 0;
        context->OMGetBlendState(nullptr, restoredFactors, &mask);
        STATE_CHECK(mask == 0x13579bdf && std::memcmp(factors, restoredFactors, sizeof(factors)) == 0);
        ComPtr<ID3D11PixelShader> pixel;
        context->PSGetShader(&pixel, nullptr, nullptr);
        STATE_CHECK(!pixel);
    }
    D3D11_TEXTURE2D_DESC stagingDesc{};
    buffer->GetDesc(&stagingDesc);
    stagingDesc.Usage = D3D11_USAGE_STAGING;
    stagingDesc.BindFlags = 0;
    stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    stagingDesc.MiscFlags = 0;
    ComPtr<ID3D11Texture2D> staging;
    STATE_CHECK(SUCCEEDED(device->CreateTexture2D(&stagingDesc, nullptr, &staging)));
    context->CopyResource(staging.Get(), buffer.Get());
    D3D11_MAPPED_SUBRESOURCE pixels{};
    STATE_CHECK(SUCCEEDED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &pixels)));
    const auto* center = static_cast<const unsigned char*>(pixels.pData) + 24 * pixels.RowPitch + 32 * 4;
    const bool drawn = center[2] > 200 && center[0] < 10 && center[1] < 10;
    context->Unmap(staging.Get(), 0);
    STATE_CHECK(drawn);
    context->ClearState();
    target.Reset();
    buffer.Reset();
    STATE_CHECK(SUCCEEDED(chain->ResizeBuffers(0, 80, 60, DXGI_FORMAT_UNKNOWN, 0)));
    backend.ReleaseAll();
    return 0;
}

int TestPresentD3D11State() {
    if (CheckPresentD3D11State(0) || CheckPresentD3D11State(D3D11_CREATE_DEVICE_SINGLETHREADED)) return 1;
    std::printf("[PASS] TestPresentD3D11State\n");
    return 0;
}
