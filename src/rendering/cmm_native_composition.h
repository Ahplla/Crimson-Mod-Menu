#pragma once

#include <d3d12.h>
#include <dcomp.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

namespace cmm::rendering {

// DirectComposition 持有透明交换链，渲染器通过同一 D3D12 队列提交画面。
// DirectComposition owns the transparent swap chain. The renderer submits through the same D3D12 queue.
class NativeComposition {
public:
    NativeComposition() = default;
    NativeComposition(const NativeComposition&) = delete;
    NativeComposition& operator=(const NativeComposition&) = delete;
    NativeComposition(NativeComposition&&) = default;
    NativeComposition& operator=(NativeComposition&&) = default;

    static HRESULT CreateSwapChain(ID3D12CommandQueue* queue, UINT width, UINT height, IDXGISwapChain3** result);
    HRESULT Initialize(HWND window, ID3D12CommandQueue* queue, UINT width, UINT height);
    IDXGISwapChain3* SwapChain() const noexcept { return swapChain_.Get(); }

private:
    Microsoft::WRL::ComPtr<IDCompositionDesktopDevice> desktop_;
    Microsoft::WRL::ComPtr<IDCompositionTarget> target_;
    Microsoft::WRL::ComPtr<IDCompositionVisual2> visual_;
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swapChain_;
};

}
