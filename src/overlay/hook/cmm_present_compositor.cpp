#include "cmm_present_backend.h"

#include "../cmm_present_batch.h"
#include "../../core/cmm_com_release.h"

#include <windows.h>
#include <dxgi1_4.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cwchar>
#include <limits>
#include <vector>

#if defined(CMM_UNIT_TESTS)
#include <cstdio>
#endif

// 本文件采用 Crimson Route 的交换链绑定代际、fence 命令环和后置合成生命周期。
// This file uses the Crimson Route swap-chain binding generation, fence command ring and post-compositing lifecycle.
namespace cmm::hook {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::size_t kDibSlots = 16;
constexpr std::size_t kMaximumBackBuffers = 16;
constexpr std::size_t kMinimumCommandFrames = 8;
constexpr std::size_t kMaximumCommandFrames = 16;
constexpr std::size_t kMaximumSparseRegions =
    crimson_route_gpu_batch::Batch::kMaximumSparseRegions;

DXGI_FORMAT TransferFormat(DXGI_FORMAT output) {
    switch (output) {
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return DXGI_FORMAT_R8G8B8A8_UNORM;
    default:
        return DXGI_FORMAT_B8G8R8A8_UNORM;
    }
}

struct DibSlot {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;
    std::uint8_t* pixels = nullptr;
    DWORD stride = 0;
    void* bits = nullptr;
    ID2D1DCRenderTarget* target = nullptr;

    void Release() {
        if (target) {
            target->Release();
            target = nullptr;
        }
        if (dc && previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        dc = nullptr;
        bitmap = nullptr;
        previous = nullptr;
        pixels = nullptr;
        stride = 0;
        bits = nullptr;
    }
};

} // namespace

// 判断颜色空间是否可由 Crimson Route 后置合成输出。
// Determine whether the Crimson Route post-compositor can output this color space.
bool IsSupportedPresentColorSpace(DXGI_COLOR_SPACE_TYPE colorSpace) noexcept {
    return colorSpace == DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 ||
           colorSpace == DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 ||
           colorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ||
           colorSpace == DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020;
}

// 查询窗口所在显示器的 Windows SDR 白参考亮度。
// Query the Windows SDR white reference luminance for the monitor hosting the window.
bool QueryMonitorSdrWhiteNits(HWND hwnd, float* outNits) {
    if (!hwnd || !outNits) return false;
    const HMONITOR monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (!monitor) return false;
    MONITORINFOEXW monitorInfo{};
    monitorInfo.cbSize = sizeof(monitorInfo);
    if (!GetMonitorInfoW(monitor, &monitorInfo)) return false;

    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) !=
            ERROR_SUCCESS ||
        pathCount == 0) {
        return false;
    }
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                           &modeCount, modes.data(), nullptr) != ERROR_SUCCESS) {
        return false;
    }

    for (const auto& path : paths) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = path.sourceInfo.adapterId;
        source.header.id = path.sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS ||
            _wcsicmp(source.viewGdiDeviceName, monitorInfo.szDevice) != 0) {
            continue;
        }
        DISPLAYCONFIG_SDR_WHITE_LEVEL level{};
        level.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
        level.header.size = sizeof(level);
        level.header.adapterId = path.targetInfo.adapterId;
        level.header.id = path.targetInfo.id;
        if (DisplayConfigGetDeviceInfo(&level.header) != ERROR_SUCCESS ||
            level.SDRWhiteLevel == 0) {
            continue;
        }
        const float nits =
            static_cast<float>(level.SDRWhiteLevel) * 80.0f / 1000.0f;
        if (std::isfinite(nits) && nits >= 20.0f && nits <= 1000.0f) {
            *outNits = nits;
            return true;
        }
    }
    return false;
}

// 读取交换链绑定的游戏窗口。
// Read the game window bound to the swap chain.
HWND GetSwapChainWindow(IDXGISwapChain* swapChain) {
    if (!swapChain) return nullptr;
    HWND window = nullptr;
    ComPtr<IDXGISwapChain1> chain1;
    if (SUCCEEDED(swapChain->QueryInterface(IID_PPV_ARGS(&chain1))) && chain1 &&
        FAILED(chain1->GetHwnd(&window))) {
        window = nullptr;
    }
    if (!window) {
        DXGI_SWAP_CHAIN_DESC description{};
        if (SUCCEEDED(swapChain->GetDesc(&description))) {
            window = description.OutputWindow;
        }
    }
    return window;
}

// 获取 COM 对象的规范身份，用 IID_IUnknown 的接口身份避免代理接口地址差异。
// Obtain a canonical COM identity through IID_IUnknown to avoid proxy-interface address differences.
std::uintptr_t CanonicalComIdentityToken(IUnknown* object) {
    if (!object) return 0;
    IUnknown* identity = nullptr;
    if (FAILED(object->QueryInterface(IID_IUnknown,
                                      reinterpret_cast<void**>(&identity))) ||
        !identity) {
        return 0;
    }
    const auto token = reinterpret_cast<std::uintptr_t>(identity);
    identity->Release();
    return token;
}

// 比较两个接口是否属于同一个 COM 对象。
// Compare whether two interfaces belong to the same COM object.
bool SameCanonicalComIdentity(IUnknown* left, IUnknown* right) {
    if (!left || !right) return false;
    const std::uintptr_t leftToken = CanonicalComIdentityToken(left);
    return leftToken != 0 && leftToken == CanonicalComIdentityToken(right);
}

// 校验帧命令队列和 D3D12 交换链位于同一设备。
// Verify that the frame command queue and D3D12 swap chain belong to the same device.
bool QueueMatchesSwapChainDevice(IDXGISwapChain* swapChain,
                                 ID3D12CommandQueue* queue) {
    if (!swapChain || !queue) return false;
    ComPtr<ID3D12Device> chainDevice;
    ComPtr<ID3D12Device> queueDevice;
    if (FAILED(swapChain->GetDevice(IID_PPV_ARGS(&chainDevice))) ||
        FAILED(queue->GetDevice(IID_PPV_ARGS(&queueDevice))) ||
        !chainDevice || !queueDevice) {
        return false;
    }
    return SameCanonicalComIdentity(chainDevice.Get(), queueDevice.Get());
}

// 同时读取传统描述与 DXGI 1.1 描述，兼容 Flip Discard 交换链未填充旧尺寸字段的情况。
// Read both the legacy and DXGI 1.1 descriptions because Flip Discard chains may leave the legacy size fields empty.
bool ReadCmmSwapChainDescription(IDXGISwapChain* swapChain,
                                 DXGI_SWAP_CHAIN_DESC* legacy,
                                 DXGI_SWAP_CHAIN_DESC1* modern) {
    if (!swapChain || !legacy || !modern ||
        FAILED(swapChain->GetDesc(legacy))) return false;
    ComPtr<IDXGISwapChain1> chain1;
    if (SUCCEEDED(swapChain->QueryInterface(IID_PPV_ARGS(&chain1))) &&
        chain1 && SUCCEEDED(chain1->GetDesc1(modern)))
        return true;
    modern->Width = legacy->BufferDesc.Width;
    modern->Height = legacy->BufferDesc.Height;
    modern->Format = legacy->BufferDesc.Format;
    modern->BufferCount = legacy->BufferCount;
    return true;
}

DXGI_FORMAT SrgbRtvFormat(DXGI_FORMAT format) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM:
        return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case DXGI_FORMAT_B8G8R8A8_UNORM:
        return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    default:
        return DXGI_FORMAT_UNKNOWN;
    }
}

bool SupportsSrgbRtv(ID3D12Device* device, DXGI_FORMAT format) {
    if (!device || format == DXGI_FORMAT_UNKNOWN) return false;
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{};
    support.Format = format;
    if (FAILED(device->CheckFeatureSupport(
            D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))))
        return false;
    constexpr D3D12_FORMAT_SUPPORT1 required =
        D3D12_FORMAT_SUPPORT1_RENDER_TARGET |
        D3D12_FORMAT_SUPPORT1_BLENDABLE |
        D3D12_FORMAT_SUPPORT1_BACK_BUFFER_CAST;
    return (support.Support1 & required) == required;
}

void CrResourceBarrier(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                       D3D12_RESOURCE_STATES before,
                       D3D12_RESOURCE_STATES after) {
    if (!list || !resource || before == after) return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition.pResource = resource;
    barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    barrier.Transition.StateBefore = before;
    barrier.Transition.StateAfter = after;
    list->ResourceBarrier(1, &barrier);
}

void ResolveCmmOutputColor(DXGI_FORMAT format, float mode, float white,
                           float studio,
                           cr_output::OutputColorTransform* color) {
    if (!color) return;
    color->mode = mode;
    color->referenceWhite = white;
    color->studioRange = studio;
    color->targetIsSrgb =
        format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
        format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB ? 1.0f : 0.0f;
    color->targetNeedsLinearComposite =
        mode < 0.5f && color->targetIsSrgb < 0.5f ? 1.0f : 0.0f;
}

// 描述 CMM 已绘制、等待上传到 Crimson Route 私有层的 BGRA8 DIB。
// Describe a CMM-rendered BGRA8 DIB awaiting upload to a Crimson Route private layer.
struct LayerDib {
    // 设备上下文。
    // Device context.
    HDC dc = nullptr;
    // DIB 位图。
    // DIB bitmap.
    HBITMAP bitmap = nullptr;
    // 原选择对象。
    // Previously selected object.
    HGDIOBJ previous = nullptr;
    // DIB 像素。
    // DIB pixels.
    std::uint8_t* pixels = nullptr;
    // DIB 行距。
    // DIB stride.
    DWORD stride = 0;
    // D2D 软件目标。
    // D2D software target.
    ID2D1DCRenderTarget* target = nullptr;

    // 释放此槽的 GDI 与 D2D 资源。
    // Release the GDI and D2D resources for this slot.
    void Release() {
        SafeRelease(&target);
        if (dc && previous) SelectObject(dc, previous);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        dc = nullptr;
        bitmap = nullptr;
        previous = nullptr;
        pixels = nullptr;
        stride = 0;
    }
};

// 保存 CMM 的一帧内容在 Crimson Route 上传槽中的修订号。
// Store the revision of one CMM frame in its Crimson Route upload slot.
struct LayerRevision {
    // 地图所属或主内容层。
    // Map or primary content layer.
    std::uint64_t main = 0;
    // 导航内容层。
    // Navigation content layer.
    std::uint64_t navigation = 0;
};

struct PresentBackend::OutputState {
    HMODULE module = nullptr;
    ID3D11Device* d3d11Device = nullptr;
    ID3D11DeviceContext* d3d11Context = nullptr;
    // D3D11 设备用于创建独立的上下文状态，提交完成后恢复游戏状态。
    // The D3D11 device creates an independent context state that is restored after submission.
    ComPtr<ID3D11Device1> privateDevice;
    // D3D11 独立状态隔离 CMM 与游戏的纹理、着色器和采样器绑定。
    // The independent D3D11 state isolates CMM and game texture, shader and sampler bindings.
    ComPtr<ID3DDeviceContextState> privateContextState;
    std::array<DibSlot, kDibSlots> dibs{};
    std::size_t dibCursor = 0;
    std::uint64_t revision = 0;
    std::array<LayerRevision, kMaximumCommandFrames> completedRevisions{};
    // 每个 backbuffer 最近一次合成的内容修订号。
    // Content revision most recently composited into each back buffer.
    std::array<std::uint64_t, kMaximumBackBuffers> completedBackBufferRevisions{};
    crimson_route_gpu_batch::HdrOverlayCompositor hdr{};
    crimson_route_gpu_batch::D3D12TextCompositor native{};
    cr_output::FullscreenLayer prepared{};
    const std::uint8_t* preparedNavigationPixels = nullptr;
    std::uint32_t preparedNavigationWidth = 0;
    std::uint32_t preparedNavigationHeight = 0;
    std::uint32_t preparedNavigationStride = 0;
    std::uint64_t preparedNavigationRevision = 0;
    std::array<D3D12_RECT, kMaximumSparseRegions> preparedDirtyRegions{};
    std::size_t preparedDirtyRegionCount = 0;
    bool preparedFullFrame = true;
    bool preparedValid = false;
    bool preparedD3d12 = false;
    std::array<ID3D12Resource*, kMaximumBackBuffers> backBuffers{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kMaximumBackBuffers> rtvs{};
    std::array<D3D12_CPU_DESCRIPTOR_HANDLE, kMaximumBackBuffers> srgbRtvs{};
    std::array<ID3D12Resource*, kMaximumBackBuffers> rtvResources{};
    // 交换链使用的 RTV 描述符堆。
    // The RTV descriptor heap used by the swap chain.
    ID3D12DescriptorHeap* rtvHeap = nullptr;
    // 单个 RTV 描述符占用的字节数。
    // The byte size occupied by one RTV descriptor.
    UINT rtvDescriptorSize = 0;
    // 目标是否支持 sRGB RTV 写入。
    // Whether the target supports sRGB RTV writes.
    bool srgbRtvSupported = false;
    // 用于 sRGB RTV 的交换链格式。
    // The swap-chain format used for the sRGB RTV.
    DXGI_FORMAT srgbRtvFormat = DXGI_FORMAT_UNKNOWN;
    // 帧命令分配器环形队列。
    // The frame command allocator ring.
    std::array<ID3D12CommandAllocator*, kMaximumCommandFrames> allocators{};
    // 帧命令列表环形队列。
    // The frame command list ring.
    std::array<ID3D12GraphicsCommandList*, kMaximumCommandFrames> lists{};
    // 每个命令槽最近一次提交的 fence 值。
    // The most recently submitted fence value for each command slot.
    std::array<UINT64, kMaximumCommandFrames> frameFenceValues{};
    // 非阻塞回收命令槽使用的 fence。
    // The fence used for nonblocking command-slot retirement.
    ID3D12Fence* fence = nullptr;
    // 最近一次提交的 fence 值。
    // The fence value from the most recent submission.
    UINT64 fenceValue = 0;
    // 实际创建的命令槽数量。
    // The number of command slots actually created.
    UINT commandFrameCount = 0;
    // 当前使用的命令槽索引。
    // The index of the current command slot.
    UINT commandFrameIndex = 0;
    ComPtr<ID3D11Texture2D> overlay;
    ComPtr<ID3D11ShaderResourceView> overlayView;
    ComPtr<ID3D11Texture2D> navigation;
    ComPtr<ID3D11ShaderResourceView> navigationView;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11ShaderResourceView> stagingView;
    std::uint64_t d3d11UploadedMainRevision = 0;
    std::uint64_t d3d11UploadedNavigationRevision = 0;
    // CMM 内容缓存与交换链资源彼此独立，重建交换链时保留。
    // CMM content cache is independent of swap-chain resources and survives their recreation.
    std::vector<std::uint8_t> cachedFrame;
    std::vector<D3D12_RECT> cachedDirtyRegions;
    UINT cachedWidth = 0;
    UINT cachedHeight = 0;
    bool cacheValid = false;
    std::uint64_t contentRevision = 0;
    bool contentChanged = false;
    bool contentFullFrame = true;

    void ReleaseBackBuffers() {
        native.Reset();
        for (ID3D12Resource*& resource : backBuffers) SafeRelease(&resource);
        rtvResources = {};
        rtvs = {};
        srgbRtvs = {};
        SafeRelease(&rtvHeap);
        for (ID3D12GraphicsCommandList*& list : lists) SafeRelease(&list);
        for (ID3D12CommandAllocator*& allocator : allocators)
            SafeRelease(&allocator);
        SafeRelease(&fence);
        frameFenceValues = {};
        fenceValue = 0;
        commandFrameCount = 0;
        commandFrameIndex = 0;
        completedRevisions = {};
        completedBackBufferRevisions = {};
        overlay.Reset();
        overlayView.Reset();
        navigation.Reset();
        navigationView.Reset();
        staging.Reset();
        stagingView.Reset();
        d3d11UploadedMainRevision = 0;
        d3d11UploadedNavigationRevision = 0;
        ID3D11RenderTargetView* noTargets[1]{};
        ID3D11ShaderResourceView* noSources[2]{};
        if (d3d11Context) {
            d3d11Context->OMSetRenderTargets(1, noTargets, nullptr);
            d3d11Context->PSSetShaderResources(0, 2, noSources);
            d3d11Context->ClearState();
            d3d11Context->Flush();
        }
        SafeRelease(&d3d11Context);
        SafeRelease(&d3d11Device);
        preparedValid = false;
        preparedDirtyRegionCount = 0;
        preparedFullFrame = true;
    }

    void ReleaseDibs() {
        for (auto& dib : dibs) dib.Release();
        dibCursor = 0;
        cacheValid = false;
        preparedValid = false;
        preparedDirtyRegionCount = 0;
        preparedFullFrame = true;
    }

    // 释放与具体交换链共享的 D2D 合成器和 DIB。
    // Release the D2D compositor and DIBs that are not specific to a swap chain.
    void ReleaseShared() {
        privateContextState.Reset();
        privateDevice.Reset();
        SafeRelease(&d3d11Context);
        SafeRelease(&d3d11Device);
        hdr.Reset();
        ReleaseDibs();
    }
};

PresentBackend::PresentBackend() : m_output(std::make_unique<OutputState>()) {}

PresentBackend::~PresentBackend() {
    ReleaseAll();
}

void PresentBackend::PrewarmSharedResources() {
    (void)EnsureSharedFactories();
}

bool PresentBackend::TryReleaseGpuResourcesWithoutWait() {
    if (!m_output) return true;
    // 重建交换链前解除游戏立即上下文对 backbuffer 的引用。
    // Release game immediate-context references to the backbuffer before swap-chain recreation.
    if (m_output->privateDevice && m_output->d3d11Context) {
        ComPtr<ID3D11DeviceContext1> context1;
        ComPtr<ID3DDeviceContextState> previousState;
        if (SUCCEEDED(m_output->d3d11Context->QueryInterface(IID_PPV_ARGS(&context1))) &&
            context1) {
            context1->SwapDeviceContextState(
                m_output->privateContextState.Get(), &previousState);
            if (previousState) {
                // 交换到私有状态后清空 RTV，解除立即上下文对 backbuffer 的引用。
                // Clear RTVs after switching to the private state so the immediate context releases backbuffer references.
                context1->OMSetRenderTargets(0, nullptr, nullptr);
                context1->ClearState();
                context1->Flush();
                // 释放前恢复游戏原始上下文状态，避免继续污染后续帧。
                // Restore the original game context state before release so later frames are not polluted.
                context1->SwapDeviceContextState(previousState.Get(), nullptr);
            }
        }
    }
    // Resize 热路径只查询本 Mod 的 fence，不等待游戏队列或阻塞渲染锁。
    // The resize hot path only queries this Mod's fence without waiting on the game queue or blocking the render lock.
    if (m_output->fence && m_output->fenceValue != 0 &&
        m_output->fence->GetCompletedValue() < m_output->fenceValue)
        return false;
    m_output->ReleaseBackBuffers();
    m_output->ReleaseShared();
    SafeRelease(&m_d2dFactory);
    SafeRelease(&m_dwriteFactory);
    m_bound = false;
    m_isD3D12 = false;
    m_swapChain = nullptr;
    m_hwnd = nullptr;
    m_width = 0;
    m_height = 0;
    m_bufferCount = 0;
    m_format = DXGI_FORMAT_UNKNOWN;
    m_colorMode = 0.0f;
    m_studioRange = 0.0f;
    m_sdrWhiteNits = 200.0f;
    m_colorSpaceChain.store(nullptr, std::memory_order_release);
    m_boundColorSpace.store(-1, std::memory_order_release);
    return true;
}

void PresentBackend::ReleaseGpuResources(bool waitForGpu) {
    if (!m_output) return;
    bool idle = true;
    if (waitForGpu) {
        const ULONGLONG start = GetTickCount64();
        while (m_output->fence && m_output->fenceValue != 0 &&
               m_output->fence->GetCompletedValue() < m_output->fenceValue &&
               GetTickCount64() - start < 5000)
            Sleep(1);
    }
    if (m_output->fence && m_output->fenceValue != 0)
        idle = m_output->fence->GetCompletedValue() >= m_output->fenceValue;
    if (!idle) return;
    m_output->ReleaseBackBuffers();
    m_output->ReleaseShared();
}

void PresentBackend::ReleaseAll() {
    ReleaseGpuResources(true);
    if (m_output && m_output->fence &&
        m_output->fenceValue != 0 &&
        m_output->fence->GetCompletedValue() < m_output->fenceValue)
        return;
    SafeRelease(&m_d3d12Device);
    SafeRelease(&m_d3d12Queue);
    SafeRelease(&m_d2dFactory);
    SafeRelease(&m_dwriteFactory);
    m_bound = false;
    m_isD3D12 = false;
    m_swapChain = nullptr;
    m_hwnd = nullptr;
    m_width = 0;
    m_height = 0;
    m_bufferCount = 0;
    m_format = DXGI_FORMAT_UNKNOWN;
    m_colorMode = 0.0f;
    m_studioRange = 0.0f;
    m_sdrWhiteNits = 200.0f;
    m_colorSpaceChain.store(nullptr, std::memory_order_release);
    m_boundColorSpace.store(-1, std::memory_order_release);
}

bool PresentBackend::EnsureSharedFactories() {
    std::lock_guard<std::mutex> lock(m_sharedInitMutex);
    if (!m_d2dFactory &&
        FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, &m_d2dFactory))) {
        return false;
    }
    if (!m_dwriteFactory &&
        FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   reinterpret_cast<IUnknown**>(&m_dwriteFactory)))) {
        return false;
    }
    return true;
}

bool PresentBackend::EnsureCompositeShaderBlobs(ID3DBlob**, ID3DBlob**) {
    return true;
}

void PresentBackend::ConfigureColorSpace(DXGI_FORMAT format, HWND window,
                                         DXGI_COLOR_SPACE_TYPE hint, bool hintValid) {
    m_colorMode = 0.0f;
    m_studioRange = 0.0f;
    m_sdrWhiteNits = 200.0f;
    if (hintValid) {
        switch (hint) {
        case DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709:
            m_colorMode = 1.0f;
            break;
        case DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020:
            m_colorMode = 2.0f;
            break;
        case DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020:
            m_colorMode = 2.0f;
            m_studioRange = 1.0f;
            break;
        default:
            break;
        }
    } else if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
        m_colorMode = 1.0f;
    } else if (format == DXGI_FORMAT_R10G10B10A2_UNORM) {
        m_colorMode = 2.0f;
    }
    float white = 0.0f;
    if (QueryMonitorSdrWhiteNits(window, &white)) m_sdrWhiteNits = white;
    m_colorSpaceChain.store(m_swapChain, std::memory_order_release);
    m_boundColorSpace.store(hintValid ? static_cast<int>(hint) : -1,
                            std::memory_order_release);
}

bool PresentBackend::BindD3D12(IDXGISwapChain* swapChain,
                               ID3D12CommandQueue* directQueue,
                               DXGI_COLOR_SPACE_TYPE hint, bool hintValid) {
    if (!swapChain || !directQueue) {
        SafeRelease(&directQueue);
        return false;
    }
    ID3D12Device* device = nullptr;
    if (FAILED(directQueue->GetDevice(IID_PPV_ARGS(&device))) || !device) {
        SafeRelease(&directQueue);
        return false;
    }
    DXGI_SWAP_CHAIN_DESC desc{};
    DXGI_SWAP_CHAIN_DESC1 desc1{};
    if (!ReadCmmSwapChainDescription(swapChain, &desc, &desc1)) {
        SafeRelease(&device);
        SafeRelease(&directQueue);
        return false;
    }
    if (!desc1.Width || !desc1.Height || !desc1.BufferCount ||
        desc.BufferCount > kMaximumBackBuffers) {
        SafeRelease(&device);
        SafeRelease(&directQueue);
        return false;
    }
    IDXGISwapChain3* chain3 = nullptr;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&chain3))) || !chain3 ||
        !TryReleaseGpuResourcesWithoutWait()) {
        SafeRelease(&device);
        SafeRelease(&chain3);
        SafeRelease(&directQueue);
        return false;
    }
    SafeRelease(&chain3);
    ReleaseGpuResources(false);
    m_d3d12Device = device;
    m_d3d12Queue = directQueue->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT ? directQueue : nullptr;
    if (!m_d3d12Queue) {
        SafeRelease(&m_d3d12Device);
        SafeRelease(&directQueue);
        return false;
    }
    m_swapChain = swapChain;
    m_hwnd = GetSwapChainWindow(swapChain);
    m_width = desc1.Width;
    m_height = desc1.Height;
    m_bufferCount = desc1.BufferCount;
    m_format = desc1.Format;
    m_isD3D12 = true;
    ConfigureColorSpace(m_format, m_hwnd, hint, hintValid);
    if (!InitializeD3D12DeviceResources()) {
        SafeRelease(&m_d3d12Queue);
        SafeRelease(&m_d3d12Device);
        m_bound = false;
        return false;
    }
    m_bound = true;
    return true;
}

bool PresentBackend::BindD3D11(IDXGISwapChain* swapChain, DXGI_COLOR_SPACE_TYPE hint,
                               bool hintValid) {
    if (!swapChain) return false;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HRESULT deviceResult = swapChain->GetDevice(
        __uuidof(ID3D11Device), reinterpret_cast<void**>(device.GetAddressOf()));
    if (FAILED(deviceResult) || !device) return false;
    device->GetImmediateContext(context.GetAddressOf());
    if (!context) {
        return false;
    }
    DXGI_SWAP_CHAIN_DESC desc{};
    DXGI_SWAP_CHAIN_DESC1 desc1{};
    if (!ReadCmmSwapChainDescription(swapChain, &desc, &desc1) ||
        !desc1.Width || !desc1.Height || !desc1.BufferCount) {
        return false;
    }
    if (!EnsureSharedFactories()) return false;
    ReleaseGpuResources(false);
    const HRESULT stateResult = device.As(&m_output->privateDevice);
    if (FAILED(stateResult)) return false;
    D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
    m_output->privateContextState.Reset();
    if (FAILED(m_output->privateDevice->CreateDeviceContextState(
            0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device),
            nullptr, &m_output->privateContextState)) ||
        !m_output->privateContextState)
        return false;
    m_swapChain = swapChain;
    m_hwnd = GetSwapChainWindow(swapChain);
    m_width = desc1.Width;
    m_height = desc1.Height;
    m_bufferCount = desc.BufferCount;
    m_format = desc1.Format;
    m_isD3D12 = false;
    ConfigureColorSpace(m_format, m_hwnd, hint, hintValid);
    if (!m_output->hdr.Initialize(device.Get())) {
        return false;
    }
    m_output->d3d11Device = device.Detach();
    m_output->d3d11Context = context.Detach();
    m_bound = true;
    return true;
}

bool PresentBackend::EnsureSoftwareDib(HMODULE selfModule) {
    if (!m_output || !m_width || !m_height || !EnsureSharedFactories()) return false;
    auto& output = *m_output;
    output.module = selfModule;
    for (auto& dib : output.dibs) {
        if (dib.target && dib.stride >= m_width * 4u) return true;
        dib.Release();
        dib.dc = CreateCompatibleDC(nullptr);
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        info.bmiHeader.biWidth = static_cast<LONG>(m_width);
        info.bmiHeader.biHeight = -static_cast<LONG>(m_height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        dib.bitmap = CreateDIBSection(dib.dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!dib.dc || !dib.bitmap || !bits) return false;
        dib.previous = SelectObject(dib.dc, dib.bitmap);
        dib.bits = bits;
        dib.pixels = static_cast<std::uint8_t*>(bits);
        dib.stride = m_width * 4u;
        const D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        const RECT rect{0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height)};
        if (FAILED(m_d2dFactory->CreateDCRenderTarget(&props, &dib.target)) ||
            !dib.target || FAILED(dib.target->BindDC(dib.dc, &rect))) {
            dib.Release();
            return false;
        }
        dib.target->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        dib.target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }
    return true;
}

bool PresentBackend::EnsureGpuD2dTarget(HMODULE) {
    return m_output && m_output->hdr.Initialize(m_output->d3d11Device);
}

void PresentBackend::ReleaseSoftwareDib() {
    if (m_output && !IsD3D12GpuIdle()) return;
    if (m_output) m_output->ReleaseDibs();
}

void PresentBackend::ReleaseGpuD2dTarget() {
    ReleaseSoftwareDib();
}

bool PresentBackend::SwapChainMatchesBinding(IDXGISwapChain* swapChain) const {
    DXGI_SWAP_CHAIN_DESC desc{};
    DXGI_SWAP_CHAIN_DESC1 desc1{};
    return ReadCmmSwapChainDescription(swapChain, &desc, &desc1) &&
           desc1.Width == m_width && desc1.Height == m_height &&
           desc1.Format == m_format &&
           (!m_isD3D12 || desc1.BufferCount == m_bufferCount);
}

bool PresentBackend::InitializeD3D12DeviceResources() {
    auto& output = *m_output;
    const auto fail = [](const char*, HRESULT) { return false; };
    output.srgbRtvFormat = SrgbRtvFormat(m_format);
    output.srgbRtvSupported = SupportsSrgbRtv(m_d3d12Device, output.srgbRtvFormat);
    D3D12_DESCRIPTOR_HEAP_DESC heap{};
    heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heap.NumDescriptors =
        static_cast<UINT>(kMaximumBackBuffers * 2u);
    HRESULT stageResult = m_d3d12Device->CreateDescriptorHeap(
        &heap, IID_PPV_ARGS(&output.rtvHeap));
    if (FAILED(stageResult)) return fail("rtv_heap", stageResult);
    output.rtvDescriptorSize =
        m_d3d12Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    const D3D12_CPU_DESCRIPTOR_HANDLE base =
        output.rtvHeap->GetCPUDescriptorHandleForHeapStart();
    for (std::size_t index = 0; index < m_bufferCount; ++index) {
        output.rtvs[index] = base;
        output.rtvs[index].ptr += static_cast<SIZE_T>(index) * output.rtvDescriptorSize;
        output.srgbRtvs[index] = base;
        output.srgbRtvs[index].ptr += static_cast<SIZE_T>(
            kMaximumBackBuffers + index) * output.rtvDescriptorSize;
        ID3D12Resource*& buffer = output.backBuffers[index];
        stageResult = m_swapChain->GetBuffer(static_cast<UINT>(index),
                                              IID_PPV_ARGS(&buffer));
        if (FAILED(stageResult) || !buffer)
            return fail("get_buffer", FAILED(stageResult) ? stageResult : E_NOINTERFACE);
        m_d3d12Device->CreateRenderTargetView(buffer, nullptr, output.rtvs[index]);
        if (output.srgbRtvSupported && output.srgbRtvFormat != DXGI_FORMAT_UNKNOWN) {
            D3D12_RENDER_TARGET_VIEW_DESC description{};
            description.Format = output.srgbRtvFormat;
            description.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
            m_d3d12Device->CreateRenderTargetView(
                buffer, &description, output.srgbRtvs[index]);
        }
        output.rtvResources[index] = buffer;
    }
    output.commandFrameCount = std::clamp<UINT>(
        static_cast<UINT>(std::max<UINT>(m_bufferCount, static_cast<UINT>(kMinimumCommandFrames))),
        1u, static_cast<UINT>(kMaximumCommandFrames));
    stageResult = m_d3d12Device->CreateFence(
        0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&output.fence));
    if (FAILED(stageResult)) return fail("fence", stageResult);
    for (UINT index = 0; index < output.commandFrameCount; ++index) {
        stageResult = m_d3d12Device->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT,
            IID_PPV_ARGS(&output.allocators[index]));
        if (FAILED(stageResult)) return fail("allocator", stageResult);
        stageResult = m_d3d12Device->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, output.allocators[index],
            nullptr, IID_PPV_ARGS(&output.lists[index]));
        if (FAILED(stageResult)) return fail("command_list", stageResult);
        stageResult = output.lists[index]->Close();
        if (FAILED(stageResult)) return fail("close", stageResult);
    }
    if (!output.native.Initialize(m_d3d12Device, m_format,
                                  static_cast<int>(m_width),
                                  static_cast<int>(m_height),
                                  static_cast<UINT>(output.commandFrameCount)))
        return fail("native_compositor", E_FAIL);
    return true;
}

bool PresentBackend::RecordD3D12Output(
    ID3D12GraphicsCommandList* list, std::size_t frame, UINT backBufferIndex,
    ID3D12Resource* target, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
    D3D12_CPU_DESCRIPTOR_HANDLE srgbRtv) {
    auto& output = *m_output;
    if (!list || !target || !output.prepared.pixels ||
        frame >= output.commandFrameCount ||
        output.commandFrameCount > kMaximumCommandFrames ||
        backBufferIndex >= output.completedBackBufferRevisions.size())
        return false;
    const bool mainUploaded = output.prepared.revision !=
        output.completedRevisions[frame].main;
    const bool navigationUploaded =
        output.preparedNavigationRevision != 0 &&
        output.preparedNavigationRevision !=
            output.completedRevisions[frame].navigation;
    if (mainUploaded || navigationUploaded) {
        if (mainUploaded && !output.native.Upload(
                list, frame, 0, output.prepared.pixels,
                output.prepared.stride, output.prepared.width,
                output.prepared.height)) return false;
        if (navigationUploaded && !output.native.Upload(
                list, frame, 1, output.preparedNavigationPixels,
                output.preparedNavigationStride,
                output.preparedNavigationWidth,
                output.preparedNavigationHeight)) return false;
    }
    cr_output::OutputColorTransform color;
    ResolveCmmOutputColor(m_format, m_colorMode, m_sdrWhiteNits,
                          m_studioRange, &color);
    const bool directSrgb = color.mode < 0.5f &&
        color.targetNeedsLinearComposite > 0.5f &&
        srgbRtv.ptr != 0 &&
        output.native.SupportsDirectSrgbComposite();
    const D3D12_RECT full{0, 0, static_cast<LONG>(m_width),
                          static_cast<LONG>(m_height)};
    // CR 的稀疏区域只用于真正变化的像素；backbuffer 轮换时仍重放完整区域。
    // Crimson Route sparse regions only cover changed pixels; rotated back buffers still replay the complete area.
    const bool currentContentOnBackBuffer =
        output.completedBackBufferRevisions[backBufferIndex] ==
        output.prepared.revision;
    const D3D12_RECT* clips = &full;
    std::size_t clipCount = 1;
    if (currentContentOnBackBuffer && !output.preparedFullFrame &&
        output.preparedDirtyRegionCount != 0) {
        clips = output.preparedDirtyRegions.data();
        clipCount = output.preparedDirtyRegionCount;
    }
    const bool mainDrawn = directSrgb
        ? output.native.RecordRegionsDirectSrgb(
              list, frame, 0, srgbRtv, static_cast<int>(m_width),
              static_cast<int>(m_height), clips, clipCount, color, false, false)
        : output.native.RecordRegions(
              list, frame, 0, target, rtv,
              static_cast<int>(m_width), static_cast<int>(m_height),
              clips, clipCount, color, false, false);
    if (!mainDrawn) return false;
    if (output.preparedNavigationRevision != 0) {
        const bool navigationDrawn = directSrgb
            ? output.native.RecordRegionsDirectSrgb(
                  list, frame, 1, srgbRtv, static_cast<int>(m_width),
                  static_cast<int>(m_height), &full, 1, color, false, false)
            : output.native.Record(
                  list, frame, 1, target, rtv,
                  static_cast<int>(m_width), static_cast<int>(m_height),
                  full, color, false, false);
        if (!navigationDrawn) return false;
    }
    if (mainUploaded)
        output.completedRevisions[frame].main = output.prepared.revision;
    if (navigationUploaded)
        output.completedRevisions[frame].navigation =
            output.preparedNavigationRevision;
    output.completedBackBufferRevisions[backBufferIndex] =
        output.prepared.revision;
    return true;
}

HRESULT PresentBackend::UploadD3D11Layers(
    ID3D11DeviceContext* context,
    const cr_output::FullscreenLayer& main,
    const std::uint8_t* navigationPixels,
    UINT navigationWidth, UINT navigationHeight,
    UINT navigationStride) {
    auto& output = *m_output;
    if (!context || !output.d3d11Device || !main.pixels ||
        main.width != m_width || main.height != m_height ||
        main.stride < m_width * 4u || !output.hdr.Initialize(
            output.d3d11Device)) return E_INVALIDARG;
    const auto uploadTexture = [&](const std::uint8_t* pixels,
                                   UINT width, UINT height, UINT stride,
                                   ID3D11Texture2D** texture,
                                   ID3D11ShaderResourceView** view) -> HRESULT {
        D3D11_TEXTURE2D_DESC description{};
        description.Width = width;
        description.Height = height;
        description.MipLevels = 1;
        description.ArraySize = 1;
        description.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        description.SampleDesc.Count = 1;
        description.Usage = D3D11_USAGE_DEFAULT;
        description.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA data{};
        data.pSysMem = pixels;
        data.SysMemPitch = stride;
        HRESULT result = output.d3d11Device->CreateTexture2D(
            &description, &data, texture);
        if (SUCCEEDED(result))
            result = output.d3d11Device->CreateShaderResourceView(
                *texture, nullptr, view);
        return result;
    };
    // 大层只在内容修订变化时重新建立；CMM 的回调仍每帧执行。
    // Rebuild the main layer only when its content revision changes; the CMM callback still runs every frame.
    if (!output.overlay ||
        main.revision != output.d3d11UploadedMainRevision) {
        output.overlayView.Reset();
        output.overlay.Reset();
        HRESULT result = uploadTexture(
            main.pixels, main.width, main.height, main.stride,
            output.overlay.ReleaseAndGetAddressOf(),
            output.overlayView.ReleaseAndGetAddressOf());
        if (FAILED(result)) return result;
        output.d3d11UploadedMainRevision = main.revision;
    }
    if (navigationPixels && navigationWidth && navigationHeight) {
        if (!output.navigation ||
            output.d3d11UploadedNavigationRevision !=
                output.preparedNavigationRevision) {
            output.navigationView.Reset();
            output.navigation.Reset();
            HRESULT result = uploadTexture(
                navigationPixels, navigationWidth, navigationHeight,
                navigationStride,
                output.navigation.ReleaseAndGetAddressOf(),
                output.navigationView.ReleaseAndGetAddressOf());
            if (FAILED(result)) return result;
            output.d3d11UploadedNavigationRevision =
                output.preparedNavigationRevision;
        }
    }
    return S_OK;
}

void PresentBackend::UpdatePreparedContent(bool* changed,
                                           bool* fullFrameChanged) {
    if (changed) *changed = false;
    if (fullFrameChanged) *fullFrameChanged = false;
    if (!m_output || m_width == 0 || m_height == 0) return;
    auto& output = *m_output;
    if (output.dibs.empty() || output.dibCursor >= output.dibs.size()) return;
    const std::size_t previousIndex = output.dibCursor;
    const DibSlot& dib = output.dibs[previousIndex];
    const std::size_t rowBytes = static_cast<std::size_t>(m_width) * 4u;
    const std::size_t bytes = rowBytes * static_cast<std::size_t>(m_height);
    if (!dib.pixels || dib.stride < rowBytes || bytes == 0) return;
    if (output.cachedFrame.size() != bytes ||
        output.cachedWidth != m_width || output.cachedHeight != m_height) {
        output.cachedFrame.assign(dib.pixels, dib.pixels + bytes);
        output.cachedWidth = m_width;
        output.cachedHeight = m_height;
        output.cachedDirtyRegions.clear();
        output.contentRevision = ++output.revision;
        if (output.contentRevision == 0) output.contentRevision = ++output.revision;
        output.contentChanged = true;
        output.contentFullFrame = true;
        if (changed) *changed = true;
        if (fullFrameChanged) *fullFrameChanged = true;
        return;
    }

    output.contentFullFrame = false;
    output.cachedDirtyRegions.clear();
    bool overflow = false;
    for (std::uint32_t row = 0; row < m_height; ++row) {
        const std::uint8_t* source =
            dib.pixels + static_cast<std::size_t>(row) * dib.stride;
        std::uint8_t* cached =
            output.cachedFrame.data() + static_cast<std::size_t>(row) * rowBytes;
        if (std::memcmp(source, cached, rowBytes) == 0) continue;
        std::size_t left = 0;
        while (left < rowBytes && source[left] == cached[left]) ++left;
        std::size_t right = rowBytes;
        while (right > left && source[right - 1] == cached[right - 1]) --right;
        left &= ~static_cast<std::size_t>(3u);
        right = (right + 3u) & ~static_cast<std::size_t>(3u);
        constexpr std::uint32_t kGuardPixels = 2u;
        const LONG spanLeft = static_cast<LONG>(
            left > kGuardPixels * 4u ? left / 4u - kGuardPixels : 0u);
        const LONG spanRight = static_cast<LONG>(std::min<UINT>(
            m_width, static_cast<UINT>(right / 4u) + kGuardPixels));
        const LONG spanTop = static_cast<LONG>(
            row > kGuardPixels ? row - kGuardPixels : 0u);
        const LONG spanBottom = static_cast<LONG>(
            std::min<UINT>(m_height, row + 1u + kGuardPixels));
        bool merged = false;
        for (D3D12_RECT& region : output.cachedDirtyRegions) {
            if (spanLeft > region.right + 1 || spanRight + 1 < region.left ||
                spanTop > region.bottom + 1 || spanBottom + 1 < region.top) {
                continue;
            }
            region.left = std::min(region.left, spanLeft);
            region.top = std::min(region.top, spanTop);
            region.right = std::max(region.right, spanRight);
            region.bottom = std::max(region.bottom, spanBottom);
            merged = true;
            break;
        }
        if (!merged) {
            if (output.cachedDirtyRegions.size() >= kMaximumSparseRegions) {
                overflow = true;
                break;
            }
            output.cachedDirtyRegions.push_back(
                {spanLeft, spanTop, spanRight, spanBottom});
        }
        std::memcpy(cached, source, rowBytes);
    }
    if (overflow) {
        output.cachedFrame.assign(dib.pixels, dib.pixels + bytes);
        output.cachedDirtyRegions.clear();
        output.contentFullFrame = true;
    }
    if (!output.cachedDirtyRegions.empty() || output.contentFullFrame) {
        output.contentChanged = true;
        output.contentRevision = ++output.revision;
        if (output.contentRevision == 0) output.contentRevision = ++output.revision;
    }
    if (changed) *changed = output.contentChanged;
    if (fullFrameChanged) *fullFrameChanged = output.contentFullFrame;
}

PresentBackend::FrameResult PresentBackend::RenderOverlayOnly(
    HMODULE selfModule, const PresentRenderCallback& renderCb) {
    FrameResult result;
    if (!m_bound || !renderCb ||
        !EnsureSoftwareDib(selfModule)) return result;
    auto& output = *m_output;
    if (output.cacheValid && output.preparedValid && !output.contentChanged &&
        output.preparedD3d12 == m_isD3D12) {
        output.prepared.pixels = output.cachedFrame.data();
        output.prepared.stride = m_width * 4u;
        output.preparedDirtyRegionCount = 0;
        output.preparedFullFrame = false;
        result.submitted = true;
        return result;
    }
    if (!IsD3D12GpuIdle()) return result;
    DibSlot& dib = output.dibs[output.dibCursor];
    dib.target->BeginDraw();
    result.keepOpen = renderCb(dib.target, static_cast<float>(m_width),
                               static_cast<float>(m_height));
    const HRESULT hr = dib.target->EndDraw();
    if (!result.keepOpen) return result;
    if (FAILED(hr)) {
        if (hr == D2DERR_RECREATE_TARGET) {
            result.recreateTarget = true;
            if (IsD3D12GpuIdle()) output.ReleaseDibs();
        }
        return result;
    }
    UpdatePreparedContent(nullptr, nullptr);
    if (!output.contentChanged && !output.cacheValid) return result;
    output.prepared = {output.cachedFrame.data(), m_width, m_height,
                       m_width * 4u, output.contentRevision};
    output.preparedDirtyRegions = {};
    output.preparedDirtyRegionCount = 0;
    output.preparedFullFrame = output.contentFullFrame;
    if (!output.contentFullFrame) {
        const std::size_t count = std::min(
            output.cachedDirtyRegions.size(), kMaximumSparseRegions);
        std::copy_n(output.cachedDirtyRegions.begin(), count,
                    output.preparedDirtyRegions.begin());
        output.preparedDirtyRegionCount = count;
    }
    output.cacheValid = true;
    output.preparedValid = true;
    output.preparedD3d12 = m_isD3D12;
    output.preparedNavigationPixels = nullptr;
    output.preparedNavigationWidth = 0;
    output.preparedNavigationHeight = 0;
    output.preparedNavigationStride = 0;
    output.preparedNavigationRevision = 0;
    result.submitted = true;
    return result;
}

bool PresentBackend::SubmitD3D12(IDXGISwapChain* swapChain,
                                 ID3D12CommandQueue* queueOverride) {
    auto& output = *m_output;
    ID3D12CommandQueue* queue = queueOverride ? queueOverride : m_d3d12Queue;
    if (!queue || !swapChain || swapChain != m_swapChain ||
        !output.preparedValid || !output.fence ||
        output.commandFrameCount == 0) return false;
    IDXGISwapChain3* chain3 = nullptr;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&chain3))) || !chain3)
        return false;
    const UINT index = chain3->GetCurrentBackBufferIndex();
    SafeRelease(&chain3);
    if (index >= m_bufferCount || index >= kMaximumBackBuffers ||
        !output.backBuffers[index] || !output.lists[0]) return false;
    std::size_t frame = kMaximumCommandFrames;
    const UINT64 completed = output.fence->GetCompletedValue();
    for (UINT offset = 0; offset < output.commandFrameCount; ++offset) {
        const UINT candidate =
            (output.commandFrameIndex + offset) % output.commandFrameCount;
        if (output.frameFenceValues[candidate] == 0 ||
            completed >= output.frameFenceValues[candidate]) {
            frame = candidate;
            break;
        }
    }
    if (frame >= kMaximumCommandFrames) return false;
    ID3D12CommandAllocator* allocator = output.allocators[frame];
    ID3D12GraphicsCommandList* list = output.lists[frame];
    if (!allocator || !list || FAILED(allocator->Reset()) ||
        FAILED(list->Reset(allocator, nullptr))) return false;
    ID3D12Resource* target = output.backBuffers[index];
    CrResourceBarrier(list, target, D3D12_RESOURCE_STATE_PRESENT,
                      D3D12_RESOURCE_STATE_RENDER_TARGET);
    const bool recorded = RecordD3D12Output(
        list, frame, index, target, output.rtvs[index], output.srgbRtvs[index]);
    if (recorded)
        CrResourceBarrier(list, target, D3D12_RESOURCE_STATE_RENDER_TARGET,
                          D3D12_RESOURCE_STATE_PRESENT);
    if (!recorded || FAILED(list->Close())) {
        list->Close();
        return false;
    }
    ID3D12CommandList* lists[]{list};
    queue->ExecuteCommandLists(1, lists);
    const UINT64 value = ++output.fenceValue;
    const HRESULT signalResult = queue->Signal(output.fence, value);
    output.frameFenceValues[frame] = value;
    output.completedRevisions[frame] =
        {output.prepared.revision, output.preparedNavigationRevision};
    if (index < output.completedBackBufferRevisions.size())
        output.completedBackBufferRevisions[index] = output.prepared.revision;
    output.commandFrameIndex = (frame + 1) % output.commandFrameCount;
    if (FAILED(signalResult)) {
        m_gpuSubmitFailed.store(true, std::memory_order_release);
        return false;
    }
    return true;
}

bool PresentBackend::SubmitD3D11(IDXGISwapChain* swapChain) {
    auto& output = *m_output;
    if (!output.preparedValid || !output.d3d11Device ||
        !output.d3d11Context) return false;
    ComPtr<ID3D11Texture2D> backBuffer;
    UINT bufferIndex = 0;
    ComPtr<IDXGISwapChain3> chain3;
    if (SUCCEEDED(swapChain->QueryInterface(IID_PPV_ARGS(&chain3))) && chain3) {
        bufferIndex = chain3->GetCurrentBackBufferIndex();
    }
    if (FAILED(swapChain->GetBuffer(
            bufferIndex, __uuidof(ID3D11Texture2D),
            reinterpret_cast<void**>(backBuffer.GetAddressOf())))) return false;
    cr_output::OutputColorTransform color;
    ResolveCmmOutputColor(m_format, m_colorMode, m_sdrWhiteNits,
                          m_studioRange, &color);
    ComPtr<ID3D11RenderTargetView> target;
    if (FAILED(output.d3d11Device->CreateRenderTargetView(
            backBuffer.Get(), nullptr, &target)) || !target) return false;
    ComPtr<ID3D11DeviceContext1> context1;
    ComPtr<ID3DDeviceContextState> previous;
    if (!output.privateDevice || !output.privateContextState ||
        FAILED(output.d3d11Context->QueryInterface(IID_PPV_ARGS(&context1))) ||
        !context1)
        return false;
    context1->SwapDeviceContextState(
        output.privateContextState.Get(), &previous);
    if (!previous) return false;
    // 即使上传或绘制失败，离开作用域也会恢复游戏上下文状态。
    // The scope guard restores the game context state even when upload or drawing fails.
    struct RestoreState {
        ID3D11DeviceContext1* context = nullptr;
        ID3DDeviceContextState* previous = nullptr;
            bool released = false;
        ~RestoreState() {
                if (!context || !previous || released) return;
            ID3D11ShaderResourceView* noSources[2]{};
            context->PSSetShaderResources(0, 2, noSources);
            context->OMSetRenderTargets(0, nullptr, nullptr);
            context->SwapDeviceContextState(previous, nullptr);
        }
    } restoreState{context1.Get(), previous.Get()};
    bool drawn = false;
    if (SUCCEEDED(UploadD3D11Layers(context1.Get(), output.prepared,
                                    output.preparedNavigationPixels,
                                    output.preparedNavigationWidth,
                                    output.preparedNavigationHeight,
                                    output.preparedNavigationStride))) {
        drawn = output.hdr.Draw(context1.Get(), target.Get(), output.overlayView.Get(),
                                color, false, true);
        if (drawn && output.navigationView) {
            const D3D11_RECT clip{0, 0, static_cast<LONG>(m_width),
                                  static_cast<LONG>(m_height)};
            drawn = output.hdr.DrawClipped(
                context1.Get(), target.Get(), output.navigationView.Get(),
                clip, color, false, true);
        }
    }
    // 在私有状态下显式解除 RTV/SRV，再由守卫恢复游戏上下文状态。
    // Release RTV and SRV bindings while the private state is active, then let the guard restore the game state.
    ID3D11ShaderResourceView* emptySources[2]{};
    context1->PSSetShaderResources(0, 2, emptySources);
    context1->OMSetRenderTargets(0, nullptr, nullptr);
    context1->Flush();
    context1->SwapDeviceContextState(previous.Get(), nullptr);
    restoreState.released = true;
    return drawn;
}

PresentBackend::FrameResult PresentBackend::SubmitPreparedOverlay(
    IDXGISwapChain* swapChain, ID3D12CommandQueue* perFrameQueue) {
    FrameResult result;
    if (!m_bound) return result;
    if (!SwapChainMatchesBinding(swapChain) || !m_output->preparedValid) {
        result.swapChainChanged = !SwapChainMatchesBinding(swapChain);
        return result;
    }
    result.submitted = m_isD3D12 ? SubmitD3D12(swapChain, perFrameQueue)
                                 : SubmitD3D11(swapChain);
    return result;
}

PresentBackend::FrameResult PresentBackend::RenderAndSubmit(
    IDXGISwapChain* swapChain, ID3D12CommandQueue* perFrameQueue,
    HMODULE selfModule, const PresentRenderCallback& renderCb) {
    FrameResult result;
    if (!m_bound || !renderCb) return result;
    if (!SwapChainMatchesBinding(swapChain)) {
        result.swapChainChanged = true;
        return result;
    }
    result = RenderOverlayOnly(selfModule, renderCb);
    if (!result.keepOpen || result.recreateTarget || !result.submitted) {
        result.submitted = false;
        return result;
    }
    result.submitted = m_isD3D12 ? SubmitD3D12(swapChain, perFrameQueue)
                                 : SubmitD3D11(swapChain);
    return result;
}

void PresentBackend::WaitD3D12Idle() {
    if (!m_output || !m_output->fence) return;
    const ULONGLONG start = GetTickCount64();
    while (m_output->fence &&
           m_output->fenceValue != 0 &&
           m_output->fence->GetCompletedValue() < m_output->fenceValue &&
           GetTickCount64() - start < 5000)
        Sleep(1);
}

bool PresentBackend::IsD3D12GpuIdle() const noexcept {
    return !m_output || !m_output->fence || !m_output->fenceValue ||
           m_output->fence->GetCompletedValue() >= m_output->fenceValue;
}

} // namespace cmm::hook
