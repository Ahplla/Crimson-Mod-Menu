#pragma once

#include <windows.h>
#include <d2d1.h>
#include <d3d11.h>
#include <d3d11_4.h>
#include <d3d12.h>
#include <dwrite.h>
#include <dxgi1_4.h>
#include <dxgi1_6.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>

namespace cmm::cr_output {
// 前向声明 CMM 的预乘 BGRA 层描述。
// Forward-declare the CMM premultiplied BGRA layer description.
struct FullscreenLayer;
} // namespace cmm::cr_output

// 本文件：PresentBackend 渲染后端声明 —— D3D12 原生命令列表合成、D3D11 兼容路径与软件 D2D DIB 回退，覆盖 SDR/scRGB/HDR10
// This file: declares the PresentBackend render backend — native D3D12 command-list compositing, the D3D11 compatibility path, and the software D2D DIB fallback, covering SDR/scRGB/HDR10.

namespace cmm::hook {

// 渲染回调：由 Present 钩子在软件 D2D DIB 上完成本帧 UI 绘制，返回 false 表示请求关闭菜单
// Render callback: invoked by the Present hook to draw the UI frame on the software D2D DIB; returning false requests closing the menu
using PresentRenderCallback = std::function<bool(ID2D1RenderTarget* dc, float width, float height)>;

// 判断是否为支持的颜色空间（对齐 CrimsonRoute IsSupportedPresentColorSpace）
// Whether the color space is supported (aligned with CrimsonRoute IsSupportedPresentColorSpace)
bool IsSupportedPresentColorSpace(DXGI_COLOR_SPACE_TYPE colorSpace) noexcept;

// 查询窗口所在显示器的 Windows SDR 白参考亮度（nits）
// Query the Windows SDR white reference level (nits) of the monitor hosting the window
bool QueryMonitorSdrWhiteNits(HWND hwnd, float* outNits);

// 从交换链读取绑定的 HWND
// Read the bound HWND from a swap chain
HWND GetSwapChainWindow(IDXGISwapChain* swapChain);

// COM 规范身份标识比较（用于验证 Queue 与 SwapChain 是否属于同一 D3D12 Device）
// Canonical COM identity comparison (verifies that a queue and a swap chain belong to the same D3D12 device)
std::uintptr_t CanonicalComIdentityToken(IUnknown* obj);
bool SameCanonicalComIdentity(IUnknown* left, IUnknown* right);
bool QueueMatchesSwapChainDevice(IDXGISwapChain* swapChain, ID3D12CommandQueue* queue);

// Present 渲染后端：D3D12 原生命令列表 + D3D11 兼容 + 软件 D2D DIB 合成
// Present render backend: native D3D12 command lists + D3D11 compatibility + software D2D DIB compositing
// 零 D3D11On12、零第三方代理设备冲突，完整支持 SDR sRGB / scRGB / HDR10 PQ (Full & Studio)
// Zero D3D11On12 and zero third-party proxy-device conflicts; full support for SDR sRGB / scRGB / HDR10 PQ (Full & Studio)
class PresentBackend {
public:
    // 后台缓冲与帧槽上限与 Crimson Route 的 16 槽资源环一致。
    // The back-buffer and frame-slot caps match the Crimson Route 16-slot resource ring.
    static constexpr std::size_t kMaxBackBuffers = 16;
    static constexpr std::size_t kFrameSlots     = 16;
    // 帧槽全部占用时的等待上限，超时后放弃本帧以避免拖动游戏线程（适当放宽以兼容帧生成队列深度）
    // Upper bound for waiting when every frame slot is busy; the frame is abandoned on timeout so the game thread is not dragged (relaxed slightly for frame-generation queue depth)
    static constexpr DWORD       kSlotBusyWaitMilliseconds = 8;

    PresentBackend();
    ~PresentBackend();

    PresentBackend(const PresentBackend&) = delete;
    PresentBackend& operator=(const PresentBackend&) = delete;

    // 尝试无等待释放 GPU 资源（用于 ResizeBuffers 回调内，绝不阻塞游戏线程）
    // Try to release GPU resources without waiting (used inside the ResizeBuffers callback; never blocks the game thread)
    // 成功时解除交换链绑定并销毁交换链相关的 GPU 资源，下一帧按当前描述重新绑定。
    // On success this unbinds the swap chain and destroys swap-chain GPU resources so the next frame rebinds from the current description.
    // 预热跨交换链共享的 D2D 与 DWrite 工厂以及合成着色器字节码（可在后台线程调用，减少首次打开菜单卡顿）
    // Prewarm swap-chain-independent D2D and DWrite factories plus composite shader blobs (safe on a background thread to avoid first-open hitches)
    void PrewarmSharedResources();

    bool TryReleaseGpuResourcesWithoutWait();

    // 释放 GPU 资源（waitForGpu=true 仅用于卸载阶段等待 GPU 空闲）
    // Release GPU resources (waitForGpu=true only during unload, when waiting for the GPU to go idle)
    void ReleaseGpuResources(bool waitForGpu);

    // 彻底释放全部资源（包括 D2D/DWrite 工厂）
    // Release everything, including the D2D/DWrite factories
    void ReleaseAll();

    // 绑定 D3D12 交换链（传入已验证的 DIRECT 队列，本函数接管其引用并在失败时释放）
    // Bind a D3D12 swap chain (takes over the reference of the validated DIRECT queue and releases it on failure)
    bool BindD3D12(IDXGISwapChain* swapChain, ID3D12CommandQueue* directQueue,
                   DXGI_COLOR_SPACE_TYPE hintedColorSpace, bool colorSpaceHintValid);

    // 绑定 D3D11 交换链
    // Bind a D3D11 swap chain
    bool BindD3D11(IDXGISwapChain* swapChain,
                   DXGI_COLOR_SPACE_TYPE hintedColorSpace, bool colorSpaceHintValid);

    // 确保软件 D2D DIB 渲染目标就绪
    // Ensure the software D2D DIB render target is ready
    bool EnsureSoftwareDib(HMODULE selfModule);
    // 确保 Crimson Route D2D 合成资源就绪，绘制内容仍使用 CMM 软件字体的预乘 BGRA 层。
    // Ensure the Crimson Route D2D compositor resources are ready while drawing CMM premultiplied BGRA layers from software fonts.
    bool EnsureGpuD2dTarget(HMODULE selfModule);

    // 渲染一帧并提交至当前交换链 backbuffer；返回绘制结果与是否保持打开
    // Render one frame and submit it to the current swap-chain back buffer; returns the draw result and whether to stay open
    struct FrameResult {
        bool keepOpen = true;
        bool recreateTarget = false;
        bool submitted = false;
        // 交换链尺寸/格式/缓冲数已与绑定时不同（未被钩住的 resize 或同地址重建），需要重新绑定
        // The swap chain's size/format/buffer count differs from the bound state (untracked resize or recreate at the same address); a rebind is needed
        bool swapChainChanged = false;
    };
    FrameResult RenderAndSubmit(IDXGISwapChain* swapChain, ID3D12CommandQueue* perFrameQueue,
                                HMODULE selfModule, const PresentRenderCallback& renderCb);

    // 仅在游戏线程完成 D2D 叠加层绘制并刷新共享纹理，不直接合成到交换链（供帧生成后置合成路径使用）
    // Render only the D2D overlay into the shared texture on the game thread without compositing to a swap chain (used by the post-frame-generation compositing path)
    FrameResult RenderOverlayOnly(HMODULE selfModule, const PresentRenderCallback& renderCb);

    // 将已绘制好的共享叠加层纹理合成到指定交换链当前后缓冲（供帧生成真实呈现线程调用，不触碰 D2D 或模组回调）
    // Composite the already-rendered shared overlay texture onto the given swap chain's current back buffer (called on the frame-generation present thread without touching D2D or mod callbacks)
    FrameResult SubmitPreparedOverlay(IDXGISwapChain* swapChain, ID3D12CommandQueue* perFrameQueue);

    bool IsBound() const noexcept { return m_bound; }
    // 颜色通知线程只读取已发布的绑定状态，不访问正在重建的渲染资源。
    // The color notification thread only reads published bind state, never resources being rebuilt.
    bool MatchesBoundColorSpace(IDXGISwapChain* chain, DXGI_COLOR_SPACE_TYPE color) const noexcept {
        const std::uint64_t binding =
            m_bindingGeneration.load(std::memory_order_acquire);
        return binding != 0 &&
            m_colorSpaceChain.load(std::memory_order_acquire) == chain &&
            m_colorSpaceGeneration.load(std::memory_order_acquire) == binding &&
            m_boundColorSpace.load(std::memory_order_acquire) == static_cast<int>(color);
    }
    bool IsD3D12() const noexcept { return m_isD3D12; }
    IDXGISwapChain* GetBoundSwapChain() const noexcept { return m_swapChain; }
    HWND GetBoundWindow() const noexcept { return m_hwnd; }
    UINT GetWidth() const noexcept { return m_width; }
    UINT GetHeight() const noexcept { return m_height; }
    bool IsGpuSubmitFailed() const noexcept { return m_gpuSubmitFailed.load(std::memory_order_acquire); }
    // 获取当前色彩模式：0=SDR, 1=scRGB (FP16), 2=HDR10_PQ (10-bit)
    // Get current color mode: 0=SDR, 1=scRGB (FP16), 2=HDR10_PQ (10-bit)
    int GetColorMode() const noexcept { return static_cast<int>(m_colorMode + 0.1f); }
    // 获取 HDR 参考白电平亮度（nits）
    // Get HDR reference paper white luminance (in nits)
    float GetPaperWhiteNits() const noexcept { return m_sdrWhiteNits; }

private:
    struct OutputState;
    // 初始化 Crimson Route 的交换链代际、RTV 缓存、命令环和 D3D12 私有合成器。
    // Initialize the Crimson Route swap-chain generation, RTV cache, command ring and D3D12 private compositor.
    bool InitializeD3D12DeviceResources();
    // 记录 Crimson Route 的 BGRA 上传和透明合成命令。
    // Record the Crimson Route BGRA upload and transparent compositing commands.
    bool RecordD3D12Output(ID3D12GraphicsCommandList* list, std::size_t frame,
                           UINT backBufferIndex, ID3D12Resource* target,
                           D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                           D3D12_CPU_DESCRIPTOR_HANDLE srgbRtv);
    // 将 CMM DIB 上传到 D3D11 私有层，不改动游戏 immediate context 的资源绑定。
    // Upload CMM DIBs to D3D11 private layers without changing game immediate-context bindings.
    HRESULT UploadD3D11Layers(ID3D11DeviceContext* context,
                              const cr_output::FullscreenLayer& main,
                              const std::uint8_t* navigationPixels,
                              UINT navigationWidth, UINT navigationHeight,
                              UINT navigationStride);
    // 比较 CMM 逐行输出，并只标记真正变化的保守矩形。
    // Compare CMM row output and mark only conservative rectangles that really changed.
    void UpdatePreparedContent(bool* changed, bool* fullFrameChanged);
    // 释放软件 DIB 资源
    // Release the software DIB resources
    void ReleaseSoftwareDib();
    // 确保共享 D2D 与 DWrite 工厂已创建
    // Ensure shared D2D and DWrite factories are created
    bool EnsureSharedFactories();
    // 确保 D3D12 合成着色器字节码已编译并缓存
    // Ensure D3D12 composite shader blobs are compiled and cached
    bool EnsureCompositeShaderBlobs(ID3DBlob** outVs, ID3DBlob** outPs);
    // 释放硬件 GPU D2D 目标资源
    // Release the hardware GPU D2D target resources
    void ReleaseGpuD2dTarget();
    // 等待 D3D12 队列空闲
    // Wait for the D3D12 queue to go idle
    void WaitD3D12Idle();
    bool IsD3D12GpuIdle() const noexcept;
    // 按格式与窗口配置交换链色彩空间（SDR sRGB / scRGB / HDR10 PQ）
    // Configure the swap-chain color space for the format and window (SDR sRGB / scRGB / HDR10 PQ)
    void ConfigureColorSpace(DXGI_FORMAT fmt, HWND wnd,
                             DXGI_COLOR_SPACE_TYPE hintedColorSpace, bool colorSpaceHintValid);
    // 通过 D3D12 命令队列提交当前帧
    // Submit the current frame through a D3D12 command queue
    bool SubmitD3D12(IDXGISwapChain* swapChain, ID3D12CommandQueue* queueOverride);
    // 通过 D3D11 设备上下文提交当前帧
    // Submit the current frame through a D3D11 device context
    bool SubmitD3D11(IDXGISwapChain* swapChain);
    // 交换链当前描述是否仍与绑定状态一致
    // Whether the swap chain's current desc still matches the bound state
    bool SwapChainMatchesBinding(IDXGISwapChain* swapChain) const;

    // 绑定状态
    // Bind state
    bool                  m_bound = false;
    std::atomic<IDXGISwapChain*> m_colorSpaceChain{nullptr};
    std::atomic<int> m_boundColorSpace{-1};
    bool                  m_isD3D12 = false;
    // 仅作身份比较，不持有引用：持有交换链引用会阻止游戏销毁并重建它（DLSS/显示模式切换）
    // Identity comparison only, no reference held: holding one would stop the game from destroying and recreating it (DLSS / display-mode switch)
    IDXGISwapChain*       m_swapChain = nullptr;
    // 交换链绑定代次：颜色通知线程用该原子值确认世代未发生变化。
    // Swap-chain binding generation used by the color-notification thread to confirm the generation is unchanged.
    std::atomic<std::uint64_t> m_bindingGeneration{0};
    // 颜色空间通知对应的精确交换链绑定代次。
    // Exact swap-chain binding generation associated with the published color space.
    std::atomic<std::uint64_t> m_colorSpaceGeneration{0};
    HWND                  m_hwnd = nullptr;
    UINT                  m_width = 0;
    UINT                  m_height = 0;
    UINT                  m_bufferCount = 0;
    DXGI_FORMAT           m_format = DXGI_FORMAT_UNKNOWN;
    // 色彩模式：0=SDR, 1=scRGB, 2=HDR10_PQ
    // Color mode: 0=SDR, 1=scRGB, 2=HDR10_PQ
    float                 m_colorMode = 0.0f;
    float                 m_sdrWhiteNits = 200.0f;
    float                 m_studioRange = 0.0f;
    // GPU 提交是否失败（失败后回退软件 DIB）
    // Whether GPU submission failed (falls back to the software DIB afterwards)
    std::atomic<bool>     m_gpuSubmitFailed{false};

    // 软件 D2D DIB 资源
    // Software D2D DIB resources
    std::mutex            m_sharedInitMutex;
    ID3DBlob*             m_cachedVsBlob = nullptr;
    ID3DBlob*             m_cachedPsBlob = nullptr;
    ID2D1Factory*         m_d2dFactory = nullptr;
    IDWriteFactory*       m_dwriteFactory = nullptr;
    ID2D1DCRenderTarget*  m_d2dTarget = nullptr;
    HDC                   m_dibDc = nullptr;
    HBITMAP               m_dibBitmap = nullptr;
    HGDIOBJ               m_dibPrevObj = nullptr;
    std::uint8_t*         m_dibPixels = nullptr;
    UINT                  m_dibStride = 0;
    // 游戏 D3D12 设备与提交队列；backbuffer RTV、命令环和 fence 由 OutputState 持有。
    // Game D3D12 device and submission queue; OutputState owns backbuffer RTVs, command rings and fences.
    ID3D12Device*               m_d3d12Device = nullptr;
    ID3D12CommandQueue*         m_d3d12Queue = nullptr;

    // Crimson Route GPU 输出生命周期与共享 D2D 资源。
    // Crimson Route GPU output lifecycle and shared D2D resources.
    std::unique_ptr<OutputState> m_output;
};

} // namespace cmm::hook
