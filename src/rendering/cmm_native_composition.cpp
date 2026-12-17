#include "cmm_native_composition.h"
#include <utility>

namespace cmm::rendering {
using Microsoft::WRL::ComPtr;

HRESULT NativeComposition::CreateSwapChain(ID3D12CommandQueue* queue, UINT width, UINT height,
                                                 IDXGISwapChain3** output) {
    if (!queue || !width || !height || !output || *output || queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT)
        return E_INVALIDARG;

    ComPtr<IDXGIFactory2> factory;
    HRESULT result = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    if (FAILED(result)) return result;

    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = width;
    desc.Height = height;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 3;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    ComPtr<IDXGISwapChain1> chain;
    result = factory->CreateSwapChainForComposition(queue, &desc, nullptr, &chain);
    if (FAILED(result)) return result;
    return chain.CopyTo(IID_PPV_ARGS(output));
}

HRESULT NativeComposition::Initialize(HWND window, ID3D12CommandQueue* queue, UINT width, UINT height) {
    if (!window) return E_INVALIDARG;
    if (swapChain_) return DXGI_ERROR_INVALID_CALL;
    NativeComposition ready;
    HRESULT result = CreateSwapChain(queue, width, height, &ready.swapChain_);
    if (FAILED(result)) return result;

    // 使用独立的合成设备，让窗口合成只消费 DXGI 交换链。
    // Use a composition device with no rendering device so window composition consumes only the DXGI swap chain.
    if (FAILED(result = DCompositionCreateDevice2(nullptr, IID_PPV_ARGS(&ready.desktop_)))) return result;
    if (FAILED(result = ready.desktop_->CreateTargetForHwnd(window, TRUE, &ready.target_))) return result;
    if (FAILED(result = ready.desktop_->CreateVisual(&ready.visual_))) return result;
    if (FAILED(result = ready.visual_->SetContent(ready.swapChain_.Get()))) return result;
    if (FAILED(result = ready.target_->SetRoot(ready.visual_.Get()))) return result;
    if (FAILED(result = ready.desktop_->Commit())) return result;
    *this = std::move(ready);
    return S_OK;
}

}
