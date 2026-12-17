#include "rendering/cmm_gfx.h"
#include "rendering/cmm_gpu_draw.h"

#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

// 本文件：滤镜通行的像素验证 —— 模糊、投影与颜色矩阵各一个已知形状，D3D11 与 D3D12 逐像素对照。
// This file: pixel proof for the filter passes — one known shape each for blur, drop shadow and the colour
// matrix, with D3D11 and D3D12 compared pixel for pixel. Two hand-written pass chains are exactly where drift
// hides, so the cross-backend comparison is the assertion that matters; the per-backend samples state what the
// effect did on its own.

#define CMM_EXPECT_FILTER(condition) do { \
    if (!(condition)) { \
        std::fprintf(stderr, "Assertion failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
        return 1; \
    } \
} while (0)

namespace {

using Microsoft::WRL::ComPtr;
using cmm::rendering::GpuDraw11;
using cmm::rendering::GpuDraw12;
using cmm::rendering::GpuDrawBatch;

constexpr unsigned kSize = 64;
constexpr unsigned kPixels = kSize * kSize * 4;

// 已知形状：16x16 不透明白方块，位于图层内部的 (24,24)。
// The known shape: a 16x16 opaque white square at (24,24) inside the layer.
constexpr float kSquareLeft = 24.0f;
constexpr float kSquareTop = 24.0f;
constexpr float kSquareRight = 40.0f;
constexpr float kSquareBottom = 40.0f;

const CrimsonColorRGBA kWhite{255, 255, 255, 255};

// ---------------------------------------------------------------- D3D11 fixture

struct Target11 {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11RenderTargetView> rtv;
    GpuDraw11 renderer;

    bool Initialize() {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                     nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = kSize;
        desc.Height = kSize;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &image)) ||
            FAILED(device->CreateRenderTargetView(image.Get(), nullptr, &rtv))) return false;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
        return renderer.Initialize(device.Get());
    }

    bool Render(const GpuDrawBatch& batch, std::vector<std::uint8_t>& pixels) {
        const float clear[4]{};
        context->ClearRenderTargetView(rtv.Get(), clear);
        if (!renderer.Record(context.Get(), rtv.Get(), kSize, kSize, batch)) return false;
        context->CopyResource(staging.Get(), image.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        pixels.resize(kPixels);
        const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
        for (unsigned y = 0; y < kSize; ++y)
            std::memcpy(pixels.data() + std::size_t(y) * kSize * 4u, source + std::size_t(y) * mapped.RowPitch,
                        kSize * 4u);
        context->Unmap(staging.Get(), 0);
        return true;
    }
};

// ---------------------------------------------------------------- D3D12 fixture

struct Target12 {
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12CommandQueue> queue;
    ComPtr<ID3D12CommandAllocator> allocator;
    ComPtr<ID3D12GraphicsCommandList> list;
    ComPtr<ID3D12Fence> fence;
    ComPtr<ID3D12DescriptorHeap> rtvHeap;
    ComPtr<ID3D12Resource> image;
    ComPtr<ID3D12Resource> readback;
    GpuDraw12 renderer;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};

    bool Initialize() {
        ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
        ComPtr<IDXGIAdapter> warp;
        if (FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&warp)))) return false;
        if (FAILED(D3D12CreateDevice(warp.Get(), D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device)))) return false;
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue)))) return false;
        if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))))
            return false;
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator.Get(), nullptr,
                                             IID_PPV_ARGS(&list)))) return false;
        if (FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) return false;
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heapDesc.NumDescriptors = 1;
        if (FAILED(device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&rtvHeap)))) return false;

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = kSize;
        desc.Height = kSize;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        const D3D12_CLEAR_VALUE clear{DXGI_FORMAT_B8G8R8A8_UNORM, {0.f, 0.f, 0.f, 0.f}};
        if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_RENDER_TARGET, &clear, IID_PPV_ARGS(&image)))) return false;
        device->CreateRenderTargetView(image.Get(), nullptr, rtvHeap->GetCPUDescriptorHandleForHeapStart());

        UINT64 totalBytes = 0;
        device->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, nullptr, nullptr, &totalBytes);
        D3D12_HEAP_PROPERTIES readHeap{};
        readHeap.Type = D3D12_HEAP_TYPE_READBACK;
        D3D12_RESOURCE_DESC readDesc{};
        readDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        readDesc.Width = totalBytes;
        readDesc.Height = readDesc.DepthOrArraySize = readDesc.MipLevels = 1;
        readDesc.SampleDesc.Count = 1;
        readDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device->CreateCommittedResource(&readHeap, D3D12_HEAP_FLAG_NONE, &readDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&readback)))) return false;
        return renderer.Initialize(device.Get(), DXGI_FORMAT_B8G8R8A8_UNORM, 1);
    }

    bool Render(const GpuDrawBatch& batch, std::vector<std::uint8_t>& pixels) {
        if (FAILED(allocator->Reset()) || FAILED(list->Reset(allocator.Get(), nullptr))) return false;
        const auto rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
        const float clear[4]{};
        list->ClearRenderTargetView(rtv, clear, 0, nullptr);
        if (!renderer.Record(list.Get(), 0, rtv, kSize, kSize, batch)) return false;
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {image.Get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                              D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE};
        list->ResourceBarrier(1, &barrier);
        D3D12_TEXTURE_COPY_LOCATION source{};
        source.pResource = image.Get();
        D3D12_TEXTURE_COPY_LOCATION destination{};
        destination.pResource = readback.Get();
        destination.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destination.PlacedFootprint = footprint;
        list->CopyTextureRegion(&destination, 0, 0, 0, &source, nullptr);
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &barrier);
        if (FAILED(list->Close())) return false;
        ID3D12CommandList* const lists[]{list.Get()};
        queue->ExecuteCommandLists(1, lists);
        if (FAILED(queue->Signal(fence.Get(), 1))) return false;
        if (FAILED(fence->SetEventOnCompletion(1, nullptr))) return false;
        void* mapped = nullptr;
        const D3D12_RANGE readRange{0, static_cast<size_t>(footprint.Footprint.RowPitch) * kSize};
        if (FAILED(readback->Map(0, &readRange, &mapped))) return false;
        pixels.resize(kPixels);
        const auto* sourceBytes = static_cast<const std::uint8_t*>(mapped);
        for (unsigned y = 0; y < kSize; ++y)
            std::memcpy(pixels.data() + std::size_t(y) * kSize * 4u,
                        sourceBytes + std::size_t(y) * footprint.Footprint.RowPitch, kSize * 4u);
        const D3D12_RANGE noWrite{0, 0};
        readback->Unmap(0, &noWrite);
        return true;
    }
};

// ---------------------------------------------------------------- batch builders

// BGRA 目标上的一个像素；返回 b、g、r、a。
// One pixel on the BGRA target: b, g, r, a.
struct Sample {
    int blue = 0, green = 0, red = 0, alpha = 0;
    int operator[](unsigned channel) const {
        switch (channel) {
            case 0: return blue;
            case 1: return green;
            case 2: return red;
            default: return alpha;
        }
    }
};

Sample At(const std::vector<std::uint8_t>& pixels, unsigned x, unsigned y) {
    const auto* pixel = pixels.data() + (std::size_t(y) * kSize + x) * 4u;
    return Sample{pixel[0], pixel[1], pixel[2], pixel[3]};
}

CrimsonLayerFilter Filter(int kind) {
    CrimsonLayerFilter filter{};
    filter.struct_size = sizeof(filter);
    filter.kind = kind;
    filter.edge = CRIMSON_BLUR_EDGE_MIRROR;
    filter.matrix_amount = 1.0f;
    filter.spread = 0.0f;
    filter.color = {0, 0, 0, 0};
    return filter;
}

// 一个图层：范围、滤镜链、内部画一个已知方块。
// One layer: bounds, filter chain and the known square drawn inside it.
bool BuildLayer(GpuDrawBatch& batch, float right, float bottom, const CrimsonLayerFilter* filters,
                unsigned filterCount, float opacity = 1.0f, bool skipFallback = false, float squareRight = kSquareRight) {
    CrimsonLayerEffect layer{};
    layer.struct_size = sizeof(layer);
    layer.left = 4.0f;
    layer.top = 4.0f;
    layer.right = right;
    layer.bottom = bottom;
    layer.opacity = opacity;
    layer.filter_count = filterCount;
    layer.filters = filterCount ? filters : nullptr;
    layer.include_game_frame = 0;

    CrimsonDrawPaint paint{};
    paint.struct_size = sizeof(paint);
    paint.layer = &layer;
    if (skipFallback) paint.flags |= CRIMSON_PAINT_LAYER_SKIP_FALLBACK;

    CrimsonDrawCommand commands[3]{};
    commands[0].kind = CRIMSON_DRAW_LAYER_BEGIN;
    commands[0].left = layer.left;
    commands[0].top = layer.top;
    commands[0].right = layer.right;
    commands[0].bottom = layer.bottom;
    commands[0].paint = &paint;
    commands[1].kind = CRIMSON_DRAW_FILL_RECT;
    commands[1].left = kSquareLeft;
    commands[1].top = kSquareTop;
    commands[1].right = squareRight;
    commands[1].bottom = kSquareBottom;
    commands[1].color = kWhite;
    commands[2].kind = CRIMSON_DRAW_LAYER_END;
    return batch.Append(commands, 3);
}

bool BuildBlur(GpuDrawBatch& batch) {
    CrimsonLayerFilter blur = Filter(CRIMSON_LAYER_BLUR);
    blur.radius = 8.0f;
    blur.quality = 0.5f;
    return BuildLayer(batch, 56.0f, 56.0f, &blur, 1);
}

bool BuildShadow(GpuDrawBatch& batch) {
    CrimsonLayerFilter shadow = Filter(CRIMSON_LAYER_SHADOW);
    shadow.radius = 8.0f;
    shadow.quality = 1.0f;
    shadow.offset[0] = 8.0f;
    shadow.offset[1] = 0.0f;
    shadow.color = {0, 0, 0, 191};
    return BuildLayer(batch, 56.0f, 56.0f, &shadow, 1);
}

bool BuildGrade(GpuDrawBatch& batch) {
    CrimsonLayerFilter grade = Filter(CRIMSON_LAYER_COLOR_MATRIX);
    // 红色通道归零，绿蓝恒等，最后一行是加性偏移。
    // Red goes to zero, green and blue stay identity, and the last row is the additive offset.
    const float matrix[20] = {
        0.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
        0.0f, 0.0f, 0.0f, 0.0f};
    std::memcpy(grade.matrix, matrix, sizeof(matrix));
    return BuildLayer(batch, 56.0f, 56.0f, &grade, 1);
}

// 被拒的滤镜链：四条滤镜超过声明的上限，图层保留但按无滤镜绘制。
// A rejected chain: four filters pass the declared cap, so the layer stays but draws unfiltered.
bool BuildRejected(GpuDrawBatch& batch) {
    CrimsonLayerFilter filters[4];
    for (auto& filter : filters) {
        filter = Filter(CRIMSON_LAYER_BLUR);
        filter.radius = 8.0f;
        filter.quality = 0.5f;
    }
    return BuildLayer(batch, 56.0f, 56.0f, filters, 4);
}

bool BuildSkip(GpuDrawBatch& batch) {
    CrimsonLayerFilter blur = Filter(CRIMSON_LAYER_BLUR);
    blur.radius = 8.0f;
    // 回退声明为跳过：拿不到离屏目标时整层不画，绝不画成不带滤镜的样子。
    // The fallback is Skip: with no offscreen target the whole layer draws nothing rather than drawing
    // unfiltered.
    return BuildLayer(batch, 56.0f, 56.0f, &blur, 1, 1.0f, true);
}

// ---------------------------------------------------------------- comparisons

// 逐像素对照：两个后端的结果必须在 1/255 之内一致。
// Pixel for pixel: the two backends have to agree within 1/255.
int CompareBackends(const std::vector<std::uint8_t>& left, const std::vector<std::uint8_t>& right,
                    const char* label) {
    if (left.size() != right.size()) {
        std::fprintf(stderr, "%s: size mismatch %zu vs %zu\n", label, left.size(), right.size());
        return 1;
    }
    for (unsigned y = 0; y < kSize; ++y) {
        for (unsigned x = 0; x < kSize; ++x) {
            const auto a = At(left, x, y);
            const auto b = At(right, x, y);
            for (unsigned channel = 0; channel < 4; ++channel) {
                const int delta = a[channel] - b[channel];
                if (delta > 1 || delta < -1) {
                    std::fprintf(stderr,
                                 "%s: D3D11 and D3D12 disagree at (%u,%u) channel %u: %d vs %d\n",
                                 label, x, y, channel, a[channel], b[channel]);
                    return 1;
                }
            }
        }
    }
    return 0;
}

// 每个用例在两个后端上各跑一次，先断言这一侧的像素，再逐像素对照。
// Run each case once per backend, assert that side's pixels, then compare the two.
template <typename Check>
int RunBoth(const char* label, const GpuDrawBatch& batch, Target11& target11, Target12& target12, Check check) {
    std::vector<std::uint8_t> pixels11, pixels12;
    if (!target11.Render(batch, pixels11)) {
        std::fprintf(stderr, "%s: D3D11 record failed\n", label);
        return 1;
    }
    if (!target12.Render(batch, pixels12)) {
        std::fprintf(stderr, "%s: D3D12 record failed\n", label);
        return 1;
    }
    if (check(pixels11) != 0 || check(pixels12) != 0) return 1;
    return CompareBackends(pixels11, pixels12, label);
}

} // namespace

int TestLayerFilterPixels() {
    Target11 target11;
    Target12 target12;
    if (!target11.Initialize()) {
        std::printf("[SKIP] TestLayerFilterPixels requires a D3D11 WARP device\n");
        return 0;
    }
    if (!target12.Initialize()) {
        std::printf("[SKIP] TestLayerFilterPixels requires a D3D12 WARP device\n");
        return 0;
    }

    // ---- 模糊：方块中心保持不透明，边缘外出现过渡，远处必须仍然为空。
    // ---- Blur: the centre stays opaque, a gradient appears outside the edge and the far field stays empty.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CMM_EXPECT_FILTER(BuildBlur(batch));
        CMM_EXPECT_FILTER(batch.LayerOperations().size() == 2);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].layer.filter_count == 1);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].filters.size() == 1);
        const int result = RunBoth("blur", batch, target11, target12,
            [](const std::vector<std::uint8_t>& pixels) {
                const auto centre = At(pixels, 32, 32);
                const auto leftEdge = At(pixels, 22, 32);
                const auto topEdge = At(pixels, 32, 20);
                const auto farCorner = At(pixels, 6, 6);
                if (centre.alpha < 240) {
                    std::fprintf(stderr, "blur: centre alpha %d should stay near opaque\n", centre.alpha);
                    return 1;
                }
                if (leftEdge.alpha <= 0 || leftEdge.alpha >= 240) {
                    std::fprintf(stderr, "blur: 2 px left of the edge alpha %d should be a partial edge\n",
                                 leftEdge.alpha);
                    return 1;
                }
                if (topEdge.alpha <= 0 || topEdge.alpha >= 240) {
                    std::fprintf(stderr, "blur: 4 px above the edge alpha %d should be a partial edge\n",
                                 topEdge.alpha);
                    return 1;
                }
                if (farCorner.alpha != 0) {
                    std::fprintf(stderr, "blur: far corner alpha %d should be zero\n", farCorner.alpha);
                    return 1;
                }
                return 0;
            });
        if (result != 0) return 1;
    }

    // ---- 投影：偏移方向出现近黑的过渡，方块本体仍然是白色，远处为空。
    // ---- Drop shadow: a near-black gradient appears in the offset direction, the square stays white and the
    // far field stays empty.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CMM_EXPECT_FILTER(BuildShadow(batch));
        const int result = RunBoth("shadow", batch, target11, target12,
            [](const std::vector<std::uint8_t>& pixels) {
                const auto centre = At(pixels, 32, 32);
                const auto offsetBand = At(pixels, 46, 32);
                const auto farCorner = At(pixels, 2, 2);
                if (centre.alpha < 240 || centre.red < 240) {
                    std::fprintf(stderr, "shadow: centre %d/%d should stay opaque white\n", centre.red,
                                 centre.alpha);
                    return 1;
                }
                if (offsetBand.alpha <= 0) {
                    std::fprintf(stderr, "shadow: offset band alpha %d should be visible\n", offsetBand.alpha);
                    return 1;
                }
                if (offsetBand.red > 16 || offsetBand.green > 16 || offsetBand.blue > 16) {
                    std::fprintf(stderr, "shadow: offset band %d/%d/%d should be near black\n", offsetBand.red,
                                 offsetBand.green, offsetBand.blue);
                    return 1;
                }
                if (offsetBand.alpha > centre.alpha) {
                    std::fprintf(stderr, "shadow: band alpha %d should stay below the content alpha %d\n",
                                 offsetBand.alpha, centre.alpha);
                    return 1;
                }
                if (farCorner.alpha != 0) {
                    std::fprintf(stderr, "shadow: far corner alpha %d should be zero\n", farCorner.alpha);
                    return 1;
                }
                return 0;
            });
        if (result != 0) return 1;
    }

    // ---- 颜色矩阵：红色通道归零，绿蓝保持，方块外为空。
    // ---- Colour matrix: red goes to zero, green and blue stay, and outside the square stays empty.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CMM_EXPECT_FILTER(BuildGrade(batch));
        const int result = RunBoth("grade", batch, target11, target12,
            [](const std::vector<std::uint8_t>& pixels) {
                const auto centre = At(pixels, 32, 32);
                const auto outside = At(pixels, 8, 8);
                if (centre.red > 2) {
                    std::fprintf(stderr, "grade: centre red %d should be zero\n", centre.red);
                    return 1;
                }
                if (centre.green < 250 || centre.blue < 250 || centre.alpha < 250) {
                    std::fprintf(stderr, "grade: centre %d/%d/%d should keep green, blue and alpha\n",
                                 centre.green, centre.blue, centre.alpha);
                    return 1;
                }
                if (outside.alpha != 0) {
                    std::fprintf(stderr, "grade: outside alpha %d should be zero\n", outside.alpha);
                    return 1;
                }
                return 0;
            });
        if (result != 0) return 1;
    }

    // ---- 被拒的滤镜链：图层照画但不带滤镜，边缘必须是硬的，并且没有任何模糊溢出。
    // ---- Rejected chain: the layer still draws, without filters, so the edge stays hard and nothing bleeds.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CMM_EXPECT_FILTER(BuildRejected(batch));
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].filtersRejected);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].layer.filter_count == 0);
        const int result = RunBoth("rejected", batch, target11, target12,
            [](const std::vector<std::uint8_t>& pixels) {
                const auto inside = At(pixels, 32, 32);
                const auto hardEdge = At(pixels, 23, 32);
                if (inside.alpha < 250) {
                    std::fprintf(stderr, "rejected: inside alpha %d should stay opaque\n", inside.alpha);
                    return 1;
                }
                if (hardEdge.alpha != 0) {
                    std::fprintf(stderr, "rejected: alpha %d one pixel outside the square should be zero\n",
                                 hardEdge.alpha);
                    return 1;
                }
                return 0;
            });
        if (result != 0) return 1;
    }

    // ---- 跳过的回退：图层带滤镜但不允许退化，公开声明只能在批次层表达，这里断言命令被接受、
    //      图层被记录，并且滤镜参数确实随命令到达批次。
    // ---- Skip fallback: the layer carries filters and refuses to degrade; the public declaration only exists at
    // the batch level, so assert the command is accepted, the layer is recorded and the filter arrives.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CMM_EXPECT_FILTER(BuildSkip(batch));
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].skipWhenUnsupported);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].filters.size() == 1);
    }

    // ---- Surface 路线：带滤镜的 PushLayer 必须真的把滤镜送进批次，否则这条能力对模组不可达。
    // ---- Surface route: the filter-carrying PushLayer has to reach the batch, otherwise the capability stays
    // unreachable for mods.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        cmm::rendering::FontStack fonts;
        cmm::gfx::Surface surface;
        surface.Attach(&batch, &fonts, kSize, kSize);
        cmm::gfx::BrushHolder white;
        {
            cmm::gfx::Brush* raw = nullptr;
            CMM_EXPECT_FILTER(surface.CreateSolidColorBrush({1.0f, 1.0f, 1.0f, 1.0f}, &raw) && raw);
            white.reset(raw);
        }
        CrimsonLayerFilter blur = Filter(CRIMSON_LAYER_BLUR);
        blur.radius = 8.0f;
        blur.quality = 0.5f;
        surface.PushLayer(cmm::gfx::MakeRect(4.0f, 4.0f, 56.0f, 56.0f), 1.0f, &blur, 1,
                          cmm::gfx::Surface::LayerFallback::DrawUnfiltered);
        surface.FillRectangle(cmm::gfx::MakeRect(kSquareLeft, kSquareTop, kSquareRight, kSquareBottom), white.get());
        surface.PopLayer();
        CMM_EXPECT_FILTER(batch.LayerOperations().size() == 2);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].kind == CRIMSON_DRAW_LAYER_BEGIN);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].layer.filter_count == 1);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].filters.size() == 1);
        CMM_EXPECT_FILTER(batch.LayerOperations()[0].filters[0].kind == CRIMSON_LAYER_BLUR);
        const int result = RunBoth("surface", batch, target11, target12,
            [](const std::vector<std::uint8_t>& pixels) {
                const auto centre = At(pixels, 32, 32);
                const auto blurredEdge = At(pixels, 22, 32);
                if (centre.alpha < 240) {
                    std::fprintf(stderr, "surface: centre alpha %d should stay near opaque\n", centre.alpha);
                    return 1;
                }
                if (blurredEdge.alpha <= 0 || blurredEdge.alpha >= 240) {
                    std::fprintf(stderr, "surface: edge alpha %d should show the blur reaching past the shape\n",
                                 blurredEdge.alpha);
                    return 1;
                }
                return 0;
            });
        if (result != 0) return 1;
    }

    // ---- 原有调用形状不变：无滤镜的 PushLayer 仍然只压不透明度，不产生图层命令。
    // ---- The old call shapes are unchanged: the unfiltered PushLayer still only pushes opacity and records no
    // layer command.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        cmm::rendering::FontStack fonts;
        cmm::gfx::Surface surface;
        surface.Attach(&batch, &fonts, kSize, kSize);
        surface.PushLayer(0.5f);
        surface.PopLayer();
        CMM_EXPECT_FILTER(batch.LayerOperations().empty());
    }

    std::printf("[PASS] TestLayerFilterPixels\n");
    return 0;
}
