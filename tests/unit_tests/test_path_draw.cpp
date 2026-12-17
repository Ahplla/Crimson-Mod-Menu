// 文件用途：路径绘制的像素级回归 —— 把路径记录成实例，用既有渲染测试的同一套 WARP 设备与回读方式提交，
// 再对凹多边形填充、带圆头连接的描边折线、旋转矩形与裁剪矩形逐点断言
// File purpose: pixel-level regression for path drawing — record paths into instances, submit them through the same
// WARP device and readback the existing render tests use, then assert sampled pixels for a concave filled polygon,
// a stroked open polyline with round joins, a rotated rectangle and a clip rectangle cutting a path.
#include "rendering/cmm_gfx.h"
#include "test_gfx_record.h"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <vector>

// 断言宏：条件不成立时打印表达式与文件行号，并使当前测试函数返回 1（失败）
// Assertion macro: on failure prints the expression and file line, and makes the current test return 1 (failure)
#define CMM_EXPECT(cond)                                                                      \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::fprintf(stderr, "Assertion failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
            return 1;                                                                         \
        }                                                                                     \
    } while (0)

namespace {

using Microsoft::WRL::ComPtr;
using cmm::gfx::Brush;
using cmm::gfx::BrushHolder;
using cmm::gfx::Color;
using cmm::gfx::Matrix;
using cmm::gfx::Point;
using cmm::gfx::Surface;
using cmm::rendering::GpuDraw11;

// 采样目标：与其它渲染测试一致的 64×64 离屏目标。
// The sampled target: the same 64x64 offscreen surface the other render tests use.
constexpr unsigned kTargetSize = 64;

// GPU 提交夹具：WARP 设备 + 离屏渲染目标 + 暂存纹理回读。
// 与 tests/unit_tests/test_dcomp_backend.cpp 的 TestNativeDraw11 同一套调用次序（延迟上下文录制、
// FinishCommandList、立即上下文执行、CopyResource 到暂存纹理后 Map），因此不需要第二套提交路径。
// GPU submit fixture: WARP device, offscreen render target and staging readback, following the same call order as
// TestNativeDraw11 in tests/unit_tests/test_dcomp_backend.cpp (record on a deferred context, FinishCommandList,
// execute on the immediate context, CopyResource into a staging texture, Map) so no second submission path exists.
struct SubmitTarget {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> immediate;
    ComPtr<ID3D11DeviceContext> deferred;
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11Texture2D> staging;
    GpuDraw11 renderer;
    unsigned width = 0;
    unsigned height = 0;

    bool Create(unsigned targetWidth, unsigned targetHeight) {
        width = targetWidth;
        height = targetHeight;
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                     nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &immediate))) return false;
        if (FAILED(device->CreateDeferredContext(0, &deferred))) return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &image)) ||
            FAILED(device->CreateRenderTargetView(image.Get(), nullptr, &target))) return false;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
        return renderer.Initialize(device.Get());
    }

    // 记录一个批次并回读：透明清屏后提交，回读结果按紧凑行存放（BGRA，每行 width*4 字节）。
    // Record one batch and read it back: clear to transparent, submit, and return tightly packed BGRA rows.
    bool Run(cmm::rendering::GpuDrawBatch& batch, std::vector<std::uint8_t>& pixels) {
        if (!renderer.Ready() || !batch.AcceptedAll()) return false;
        const float transparent[4]{};
        deferred->ClearRenderTargetView(target.Get(), transparent);
        if (!renderer.Record(deferred.Get(), target.Get(), width, height, batch)) return false;
        deferred->OMSetRenderTargets(0, nullptr, nullptr);
        ComPtr<ID3D11CommandList> commands;
        if (FAILED(deferred->FinishCommandList(FALSE, &commands))) return false;
        immediate->ExecuteCommandList(commands.Get(), TRUE);
        immediate->CopyResource(staging.Get(), image.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(immediate->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        pixels.assign(std::size_t(width) * height * 4, 0);
        const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
        for (unsigned y = 0; y < height; ++y)
            std::memcpy(pixels.data() + std::size_t(y) * width * 4,
                        source + std::size_t(y) * mapped.RowPitch, std::size_t(width) * 4);
        immediate->Unmap(staging.Get(), 0);
        return true;
    }

    // 像素指针：回读结果是 BGRA，通道顺序与渲染目标的 DXGI 格式一致。
    // Pixel accessor: the readback is BGRA, matching the render target's DXGI format.
    static const std::uint8_t* At(const std::vector<std::uint8_t>& pixels, unsigned x, unsigned y) {
        return pixels.data() + (std::size_t(y) * kTargetSize + x) * 4;
    }
};

// 一个采样点：want 为真表示应当被图形覆盖，为假表示应当完全空白。
// One sample: want true means the pixel must be covered, false means it must stay empty.
struct Sample {
    unsigned x;
    unsigned y;
    bool want;
};

// 覆盖率断言：被覆盖处要求接近实心（>=200），空白处要求接近透明（<=24）。
// 采样点都离边缘至少 1.5 像素，因此解析抗锯齿的边缘不会落在容差之外。
// Coverage assertion: covered pixels must be near solid (>=200) and empty ones near transparent (<=24). Every
// sample sits at least 1.5 pixels from an edge, so the analytical antialiased border never falls outside the
// tolerance.
bool Verify(const char* name, const std::vector<std::uint8_t>& pixels, std::initializer_list<Sample> samples) {
    bool ok = true;
    for (const auto& sample : samples) {
        const auto* pixel = SubmitTarget::At(pixels, sample.x, sample.y);
        const bool covered = pixel[3] >= 200;
        const bool empty = pixel[3] <= 24;
        if ((sample.want && !covered) || (!sample.want && !empty)) {
            std::fprintf(stderr,
                "[FAIL] TestPathDraw %s: sampled (%u,%u), wanted %s, got bgra=%u,%u,%u,%u\n",
                name, sample.x, sample.y, sample.want ? "covered" : "empty",
                pixel[0], pixel[1], pixel[2], pixel[3]);
            ok = false;
        }
    }
    return ok;
}

BrushHolder White(Surface& surface) {
    Brush* raw = nullptr;
    if (!surface.CreateSolidColorBrush({1.0f, 1.0f, 1.0f, 1.0f}, &raw) || !raw) return {};
    return BrushHolder(raw);
}

} // namespace

// 路径绘制的四条像素断言：凹多边形填充、圆头连接描边、旋转矩形与裁剪。
// The four pixel assertions of path drawing: concave fill, round-joined stroke, rotated rectangle and clipping.
int TestPathDraw() {
    SubmitTarget gpu;
    if (!gpu.Create(kTargetSize, kTargetSize)) {
        // 没有可用设备时跳过，与既有渲染测试对硬件缺失的处理一致。
        // Skip without a usable device, matching how the existing render tests handle missing hardware.
        std::printf("[SKIP] TestPathDraw requires a D3D11 WARP device\n");
        return 0;
    }

    cmm::test::GfxRecord record;
    record.Attach(kTargetSize, kTargetSize);
    auto white = White(record.surface);
    CMM_EXPECT(white != nullptr);

    // 1. 凹多边形：右侧 V 形凹口不能被包围框填满。
    // 顶点 (8,8) (56,8) (32,32) (56,56) (8,56)，凹口在右中，耳切法只覆盖真实内部。
    // 1. Concave polygon: the V-shaped notch on the right must not be filled by a bounding box. Vertices are
    // (8,8) (56,8) (32,32) (56,56) (8,56) with the notch on the right, and ear clipping covers only the interior.
    {
        const Point concave[] = {{8.0f, 8.0f}, {56.0f, 8.0f}, {32.0f, 32.0f},
                                 {56.0f, 56.0f}, {8.0f, 56.0f}};
        record.Begin();
        record.surface.FillPath(concave, 5, white.get());
        CMM_EXPECT(record.Instances().size() == 3);   // 五边形耳切后正好三个三角形
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(Verify("concave fill", pixels,
            {{20, 32, true},    // 凹口左侧的实体内部
             {50, 32, false},   // 凹口内部：包围框方案会误填这里
             {32, 10, true},    // 上沿
             {32, 54, true},    // 下沿
             {4, 32, false}})); // 多边形左侧之外
    }

    // 2. 圆头连接的描边折线：拐点补圆，端帽补圆；出现尖角说明退化成了斜接。
    // 2. Stroked open polyline with round joins: the joint and both ends get discs, and a spike would mean the join
    // degenerated into a miter.
    {
        const Point polyline[] = {{12.0f, 48.0f}, {32.0f, 16.0f}, {52.0f, 48.0f}};
        record.Begin();
        record.surface.DrawPath(polyline, 3, white.get(), 6.0f, false);
        // 两段线段 + 三个圆（一个连接、两个端帽）。
        // Two segments plus three discs (one join and two caps).
        CMM_EXPECT(record.Instances().size() == 5);
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(Verify("stroke joins", pixels,
            {{20, 34, true},    // 第一段线身
             {44, 34, true},    // 第二段线身
             {32, 16, true},    // 拐点圆头连接
             {32, 11, false},   // 圆头之外：斜接连接会在这里补出尖角
             {10, 48, true},    // 左端圆头端帽
             {6, 48, false}})); // 端帽之外
    }

    // 3. 旋转矩形：45° 的正方形应画成菱形，包围框会把四个角也涂满。
    // 3. Rotated rectangle: a 45-degree square becomes a diamond, while the bounding box would also fill its corners.
    {
        record.Begin();
        // 组合顺序与公共矩阵一致：先平移到居中，再旋转，最后移到目标中心。
        // Composition matches the shared matrix: centre the square first, rotate it, then move it to the target's
        // centre.
        record.surface.SetTransform(Matrix::Translation(32.0f, 32.0f) * Matrix::Rotation(45.0f) *
            Matrix::Translation(-10.0f, -10.0f));
        record.surface.FillRectangle(cmm::gfx::MakeRect(0.0f, 0.0f, 20.0f, 20.0f), white.get());
        record.surface.SetTransform(Matrix::Identity());
        // 旋转矩形走两个三角形，不再是一个轴对齐矩形实例。
        // The rotated rectangle takes two triangles instead of one axis-aligned rectangle instance.
        CMM_EXPECT(record.Instances().size() == 2);
        CMM_EXPECT(cmm::test::Near(record.Instances()[0].params[0], 7.0f));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(Verify("rotated rect", pixels,
            {{32, 32, true},    // 中心
             {32, 22, true},    // 菱形的上顶附近（半对角线约 14.1）
             {21, 32, true},    // 左顶附近
             {44, 44, false},   // 包围框的角：菱形之外
             {20, 20, false}}));
    }

    // 4. 裁剪矩形切断路径：路径铺满目标，裁剪只留下左上 32×32。
    // 4. A clip rectangle cutting a path: the path covers the target and the clip keeps only the top-left 32x32.
    {
        const Point full[] = {{0.0f, 0.0f}, {64.0f, 0.0f}, {64.0f, 64.0f}, {0.0f, 64.0f}};
        record.Begin();
        record.surface.PushAxisAlignedClip(cmm::gfx::MakeRect(0.0f, 0.0f, 32.0f, 32.0f));
        record.surface.FillPath(full, 4, white.get());
        record.surface.PopAxisAlignedClip();
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(Verify("clipped path", pixels,
            {{12, 12, true},    // 裁剪内、路径内
             {31, 31, true},    // 裁剪的最后一个像素
             {40, 12, false},   // 裁剪外：路径仍然覆盖这里
             {12, 40, false},   // 裁剪外：路径仍然覆盖这里
             {40, 40, false}}));
    }

    // 5. 同一份点集在两次提交中稳定：第二次渲染必须与第一次逐字节相同。
    // 5. The same point set is stable across submissions: the second render must match the first byte for byte.
    {
        const Point triangle[] = {{10.0f, 10.0f}, {54.0f, 20.0f}, {24.0f, 54.0f}};
        std::vector<std::uint8_t> first, second;
        record.Begin();
        record.surface.FillPath(triangle, 3, white.get());
        CMM_EXPECT(gpu.Run(record.batch, first));
        record.Begin();
        record.surface.FillPath(triangle, 3, white.get());
        CMM_EXPECT(gpu.Run(record.batch, second));
        CMM_EXPECT(first == second);
    }

    std::printf("[PASS] TestPathDraw\n");
    return 0;
}
