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
using cmm::gfx::Bitmap;
using cmm::gfx::BitmapHolder;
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
    bool Run(cmm::rendering::GpuDrawBatch& batch, std::vector<std::uint8_t>& pixels, bool direct = false) {
        if (!renderer.Ready() || !batch.AcceptedAll()) return false;
        const float transparent[4]{};
        auto* draw = direct ? immediate.Get() : deferred.Get();
        draw->ClearRenderTargetView(target.Get(), transparent);
        if (!renderer.Record(draw, target.Get(), width, height, batch)) return false;
        draw->OMSetRenderTargets(0, nullptr, nullptr);
        if (!direct) {
            ComPtr<ID3D11CommandList> commands;
            if (FAILED(deferred->FinishCommandList(FALSE, &commands))) return false;
            immediate->ExecuteCommandList(commands.Get(), TRUE);
        }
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
    // 位图用例的通道判据（BGRA 下标，-1 表示不判通道）：用来钉住旋转后采样到贴图的哪一半。
    // Channel criterion for bitmap cases (BGRA index, -1 disables it): it pins which half of the sprite a rotated
    // quad sampled.
    int channel = -1;
    bool channelHigh = true;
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
        bool channelOk = true;
        if (sample.want && sample.channel >= 0) {
            const int value = pixel[sample.channel];
            channelOk = sample.channelHigh ? value >= 200 : value <= 40;
            if (!channelOk)
                std::fprintf(stderr, "[FAIL] TestPathDraw %s: (%u,%u) channel %d is %d, wanted %s high/low\n",
                             name, sample.x, sample.y, sample.channel, value,
                             sample.channelHigh ? "high" : "low");
        }
        if ((sample.want && !covered) || (!sample.want && !empty) || !channelOk) {
            std::fprintf(stderr,
                "[FAIL] TestPathDraw %s: sampled (%u,%u), wanted %s, got bgra=%u,%u,%u,%u\n",
                name, sample.x, sample.y, sample.want ? "covered" : "empty",
                pixel[0], pixel[1], pixel[2], pixel[3]);
            ok = false;
        }
    }
    return ok;
}

// 常驻图像提供者：批次第一次遇到某个身份时来取像素，之后只按身份复用图集块，不再传输。
// Resident image provider: the batch asks for pixels the first time it meets an identity and afterwards reuses the
// atlas block by identity alone, so nothing travels again.
struct ResidentProvider {
    std::vector<std::uint8_t> pixels;
    std::uint64_t knownId = 0;
    std::uint64_t version = 1;
    // 取像素次数：用来证明第二次使用同一个身份时提供者不再被询问。
    // How often pixels were fetched: it proves a second use of the same identity never asks the provider again.
    std::uint64_t* asks = nullptr;

    static bool Fetch(void* context, std::uint64_t id, const std::uint8_t** pixels, unsigned* width,
                      unsigned* height, unsigned* stride, std::uint64_t* revision) {
        auto& self = *static_cast<ResidentProvider*>(context);
        if (!self.knownId || id != self.knownId || self.pixels.empty()) return false;
        if (self.asks) ++*self.asks;
        *pixels = self.pixels.data();
        *width = 4;
        *height = 4;
        *stride = 16;
        *revision = self.version;
        return true;
    }
};

BrushHolder White(Surface& surface) {
    Brush* raw = nullptr;
    if (!surface.CreateSolidColorBrush({1.0f, 1.0f, 1.0f, 1.0f}, &raw) || !raw) return {};
    return BrushHolder(raw);
}

} // namespace

// 路径绘制的像素断言：凹多边形填充、圆头连接描边、旋转矩形、裁剪与旋转位图。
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
    {
        record.Begin();
        CrimsonDrawCommand commands[3]{};
        commands[0].kind = commands[1].kind = CRIMSON_DRAW_STATE_CLIP;
        commands[0].left = 4.f;
        commands[0].right = 16.f;
        commands[1].left = 24.f;
        commands[1].right = 36.f;
        commands[0].bottom = commands[1].bottom = 48.f;
        commands[2].kind = CRIMSON_DRAW_FILL_RECT;
        commands[2].right = commands[2].bottom = 48.f;
        commands[2].color = {255, 255, 255, 255};
        CMM_EXPECT(record.batch.AppendSubmission(commands, 3));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(SubmitTarget::At(pixels, 28, 20)[3] == 0);
        CMM_EXPECT(SubmitTarget::At(pixels, 8, 20)[3] == 0);
    }
    {
        std::vector<CrimsonPathPoint> points(2049);
        for (std::size_t i = 0; i < points.size(); ++i)
            points[i] = {8.5f + 48.f * static_cast<float>(i) / 2048.f, 32.5f};
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_PATH_STROKE;
        command.left = points.front().x;
        command.right = points.back().x;
        command.top = command.bottom = 32.5f;
        command.path_points = points.data();
        command.path_point_count = static_cast<std::uint32_t>(points.size());
        command.stroke_width = 3.5f;
        command.color = {255, 255, 255, 128};
        record.Begin();
        CMM_EXPECT(record.batch.AppendSubmission(&command, 1));
        auto invalid = command;
        invalid.path_point_count = CRIMSON_DRAW_MAX_STROKE_POINTS + 1;
        CMM_EXPECT(!record.batch.AppendSubmission(&invalid, 1));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(SubmitTarget::At(pixels, 32, 32)[3] == 128);
        for (std::size_t i = 3; i < pixels.size(); i += 4) CMM_EXPECT(pixels[i] <= 128);
    }
    {
        const std::uint8_t source[]{0, 0, 255, 255, 0, 255, 0, 255};
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_BGRA;
        command.left = command.top = 8;
        command.right = command.bottom = 48;
        command.pixels = source;
        command.pixel_width = 2;
        command.pixel_height = 1;
        command.stride = command.byte_count = sizeof(source);
        command.source_left = 1;
        command.source_right = 2;
        command.source_bottom = 1;
        command.tint = {255, 128, 255, 128};
        record.Begin();
        CMM_EXPECT(record.batch.AppendSubmission(&command, 1));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        const auto* pixel = SubmitTarget::At(pixels, 20, 20);
        CMM_EXPECT(pixel[0] == 0 && pixel[1] == 64 && pixel[2] == 0 && pixel[3] == 128);

        record.Begin();
        auto shear = Matrix::Identity();
        shear.m21 = 0.5f;
        record.batch.SetTransform(shear);
        CMM_EXPECT(record.batch.AppendSubmission(&command, 1));
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        pixel = SubmitTarget::At(pixels, 30, 20);
        CMM_EXPECT(pixel[0] == 0 && pixel[1] == 64 && pixel[2] == 0 && pixel[3] == 128);
        CMM_EXPECT(SubmitTarget::At(pixels, 14, 40)[3] == 0);
    }

    // 1. 凹多边形：右侧 V 形凹口不能被包围框填满。
    // 顶点 (8,8) (56,8) (32,32) (56,56) (8,56)，凹口在右中，耳切法只覆盖真实内部。
    // 1. Concave polygon: the V-shaped notch on the right must not be filled by a bounding box. Vertices are
    // (8,8) (56,8) (32,32) (56,56) (8,56) with the notch on the right, and ear clipping covers only the interior.
    {
        const Point concave[] = {{8.0f, 8.0f}, {56.0f, 8.0f}, {32.0f, 32.0f},
                                 {56.0f, 56.0f}, {8.0f, 56.0f}};
        record.Begin();
        record.surface.FillPath(concave, 5, white.get());
        CMM_EXPECT(!record.Instances().empty() && record.Instances().front().params[0] == 11.f);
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
        CMM_EXPECT(!record.Instances().empty() && record.Instances().front().params[0] == 11.f);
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

    // 交叉和折返的半透明描边只混合一次，闭合路径保留内部空洞。
    // A crossing, retracing translucent stroke blends once, and a closed stroke keeps its hole.
    {
        const Point crossing[]{{8.5f, 8.5f}, {56.5f, 56.5f}, {8.5f, 56.5f},
                               {56.5f, 8.5f}, {8.5f, 56.5f}, {10.f, 53.f}};
        record.Begin();
        CMM_EXPECT(record.batch.StrokePath(crossing, 6, {255, 255, 255, 128}, 3.5f, false, nullptr));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(SubmitTarget::At(pixels, 32, 32)[3] == 128);
        std::vector<std::uint8_t> direct;
        CMM_EXPECT(gpu.Run(record.batch, direct, true) && direct == pixels);
        for (std::size_t i = 3; i < pixels.size(); i += 4) CMM_EXPECT(pixels[i] <= 128);

        const Point loop[]{{12.5f, 12.5f}, {51.5f, 12.5f}, {51.5f, 51.5f}, {12.5f, 51.5f}};
        record.Begin();
        CMM_EXPECT(record.batch.StrokePath(loop, 4, {255, 255, 255, 128}, 3.5f, true, nullptr));
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(SubmitTarget::At(pixels, 12, 32)[3] == 128);
        CMM_EXPECT(SubmitTarget::At(pixels, 32, 32)[3] == 0);
    }

    // 3. 旋转矩形：45° 的正方形应画成菱形，包围框会把四个角也涂满。
    // 3. Rotated rectangle: a 45-degree square becomes a diamond, while the bounding box would also fill its corners.
    {
        record.Begin();
        // 公共矩阵的 A * B 先应用 A：因此先居中正方形，再旋转，最后移到目标中心。
        // The shared matrix applies A first in A * B, so the square is centred first, rotated next and moved to
        // the target centre last.
        record.surface.SetTransform(Matrix::Translation(-10.0f, -10.0f) * Matrix::Rotation(45.0f) *
            Matrix::Translation(32.0f, 32.0f));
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

    // 5. 旋转位图：贴图按真实四个角发射，每角自带 uv，因此内容与方向都随旋转正确。
    // 位图为 8×8，左半红右半绿；45° 旋转后左半落在左上、右半落在右下，
    // 而包围框方案会把贴图摊成轴对齐方块，并把菱形之外的包围框角落也涂上颜色。
    // 5. Rotated bitmap: the sprite goes out with its four real corners and a uv per corner, so both its content and
    // its orientation follow the rotation. The bitmap is 8x8 with a red left half and a green right half; after a
    // 45-degree rotation the red half lands up-left and the green half down-right, while a bounding-box draw would
    // smear the sprite into an axis-aligned square and also paint the diamond's bounding-box corners.
    {
        std::vector<std::uint8_t> texels(std::size_t(8) * 8 * 4, 0);
        for (unsigned y = 0; y < 8; ++y) {
            for (unsigned x = 0; x < 8; ++x) {
                auto* texel = texels.data() + (std::size_t(y) * 8 + x) * 4;
                // 预乘 BGRA：左半红 (0,0,255,255)，右半绿 (0,255,0,255)。
                // Premultiplied BGRA: the left half is red (0,0,255,255) and the right half green (0,255,0,255).
                if (x < 4) texel[2] = 255; else texel[1] = 255;
                texel[3] = 255;
            }
        }
        Bitmap* rawBitmap = nullptr;
        CMM_EXPECT(record.surface.CreateBitmapFromPixels(texels.data(), 8, 8, 8 * 4, &rawBitmap));
        BitmapHolder bitmap(rawBitmap);
        record.Begin();
        // 公共矩阵的 A * B 先应用 A：先居中位图，再旋转，最后移到目标中心。
        // The shared matrix applies A first in A * B: centre the bitmap, rotate it, then move it to the centre.
        record.surface.SetTransform(Matrix::Translation(-10.0f, -10.0f) * Matrix::Rotation(45.0f) *
            Matrix::Translation(32.0f, 32.0f));
        record.surface.DrawBitmap(bitmap.get(), cmm::gfx::MakeRect(0.0f, 0.0f, 20.0f, 20.0f));
        record.surface.SetTransform(Matrix::Identity());
        // 旋转位图仍是一个界面位图实例，但携带真实 UV 基底：两条 20px 边旋转 45° 后各 14.142px。
        // A rotated bitmap stays one UI bitmap instance and now carries the real UV basis: two 20px edges rotated by
        // 45 degrees, so 14.142px each.
        CMM_EXPECT(record.Instances().size() == 1);
        const auto& sprite = record.Instances()[0];
        CMM_EXPECT(cmm::test::Near(sprite.params[0], 6.0f));
        CMM_EXPECT(cmm::test::Near(sprite.uvBasis[0], 14.142f));
        CMM_EXPECT(cmm::test::Near(sprite.uvBasis[1], 14.142f));
        CMM_EXPECT(cmm::test::Near(sprite.uvBasis[2], -14.142f));
        CMM_EXPECT(cmm::test::Near(sprite.uvBasis[3], 14.142f));
        // bounds 的左上角是四边形的原点角（着色器按 bounds.xy + u*basis.xy + v*basis.zw 摆顶点），
        // 写入包围框左上角会让整个平行四边形平移错位，这条断言正是为那次回归加的。
        // bounds' top-left is the quad's origin corner, because the shader places vertices as
        // bounds.xy + u*basis.xy + v*basis.zw; writing the bounding box corner shifts the whole parallelogram, and
        // this assertion exists because of exactly that regression.
        CMM_EXPECT(cmm::test::Near(sprite.bounds[0], 32.0f));
        CMM_EXPECT(cmm::test::Near(sprite.bounds[1], 17.858f));
        CMM_EXPECT(cmm::test::Near(sprite.bounds[2], 46.142f));
        CMM_EXPECT(cmm::test::Near(sprite.bounds[3], 46.142f));
        // 采样点沿 TL→BR 对角线：左上取到红半（R 高、G 低），右下取到绿半；菱形之外与包围框角落都为空。
        // Samples along the TL-to-BR diagonal: the up-left pixel reads the red half, the down-right pixel the green
        // half, and both the outside of the diamond and its bounding-box corner stay empty.
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(Verify("rotated sprite", pixels, {{27, 27, true, 2, true},
                                                     {27, 27, true, 1, false},
                                                     {36, 36, true, 1, true},
                                                     {36, 36, true, 2, false},
                                                     {44, 44, false},
                                                     {20, 20, false}}));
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

    // 6. 常驻图像命令（CRIMSON_DRAW_IMAGE = 27）：批次汇点按身份向提供者取一次像素，随后只发一个四边形实例，
    //    因此每帧没有像素上传；未知身份按 ABI 让整批失败，而不是画个空方块。
    // 6. The resident image command (CRIMSON_DRAW_IMAGE = 27): the batch sink fetches pixels from the provider once
    //    per identity and then emits a single quad instance, so no pixels travel per frame; an unknown identity fails
    //    the whole batch as the ABI documents instead of drawing an empty box.
    {
        ResidentProvider provider;
        provider.knownId = 41;
        provider.pixels.assign(4 * 16, 0);
        for (unsigned y = 0; y < 4; ++y)
            for (unsigned x = 0; x < 4; ++x) {
                auto* pixel = provider.pixels.data() + (std::size_t(y) * 4 + x) * 4;
                pixel[2] = 255; // 预乘红：B=0、G=0、R=255、A=255
                pixel[3] = 255;
            }
        CrimsonDrawCommand image{};
        image.kind = CRIMSON_DRAW_IMAGE;
        image.image_id = provider.knownId;
        image.left = 20.0f;
        image.top = 20.0f;
        image.right = 44.0f;
        image.bottom = 44.0f;
        image.tint = {255, 255, 255, 255};
        image.image_opacity = 1.0f;
        // 没有提供者时身份无法解析：整批失败，且不留下半个实例。
        // With no provider the identity cannot resolve: the batch fails and no half instance is left behind.
        record.Begin();
        CMM_EXPECT(!record.batch.Append(&image, 1));
        CMM_EXPECT(record.Instances().empty());
        record.batch.SetImageProvider(&ResidentProvider::Fetch, &provider);
        record.Begin();
        CMM_EXPECT(record.batch.Append(&image, 1));
        CMM_EXPECT(record.Instances().size() == 1);
        const auto& resident = record.Instances()[0];
        CMM_EXPECT(cmm::test::Near(resident.params[0], 6.0f));
        CMM_EXPECT(cmm::test::Near(resident.bounds[0], 20.0f) && cmm::test::Near(resident.bounds[1], 20.0f) &&
                   cmm::test::Near(resident.bounds[2], 44.0f) && cmm::test::Near(resident.bounds[3], 44.0f));
        CMM_EXPECT(cmm::test::Near(resident.color[3], 1.0f));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        CMM_EXPECT(Verify("resident image", pixels, {{32, 32, true, 2, true}, {12, 12, false}, {52, 52, false}}));
        // 第二次使用同一个身份：不再问提供者，仍是一条命令一个实例。
        // Second use of the same identity: the provider is not asked again and one command still yields one instance.
        std::uint64_t asks = 0;
        provider.asks = &asks;
        record.Begin();
        CMM_EXPECT(record.batch.Append(&image, 1));
        CMM_EXPECT(asks == 0 && record.Instances().size() == 1);
        // 同一标签和命令不能遮蔽常驻图像更新。
        // An unchanged tag and command must still observe a resident image update.
        record.batch.SetImageRevisionProvider([](void* context, std::uint64_t) {
            return static_cast<ResidentProvider*>(context)->version;
        }, &provider);
        for (unsigned pass = 0; pass < 3; ++pass) {
            if (pass == 2) ++provider.version;
            record.Begin();
            record.batch.SetSubmissionTag("image_test", "main");
            CMM_EXPECT(record.batch.Append(&image, 1));
            CMM_EXPECT(asks == (pass == 2 ? 1u : 0u));
        }
        record.batch.SetImageRevisionProvider(nullptr, nullptr);
        // 不透明度为零：实例仍然记录，但 alpha 归零，因此不画出任何像素（与直通目标的口径一致）。
        // Zero opacity: the instance is still recorded, but its alpha is zero, so it paints nothing — matching the
        // direct-target path.
        image.image_opacity = 0.0f;
        record.Begin();
        CMM_EXPECT(record.batch.Append(&image, 1));
        CMM_EXPECT(record.Instances().size() == 1);
        CMM_EXPECT(cmm::test::Near(record.Instances()[0].color[3], 0.0f));
        record.batch.SetImageProvider(nullptr, nullptr);
    }

    // 7. 状态命令走批次：旋转矩形在「批次路线」与「绘制目标路线」上必须得到同一组实例与同一张图。
    //    断言角点而非只断言数量 —— 数量正是让旋转精灵缺陷藏起来的原因。
    // 7. State commands through the batch: a rotated rectangle must yield the same instances and the same image on
    //    the batch route as on the drawing-target route. Corners are asserted, not just counts — counts are exactly
    //    what let the rotated-sprite defect hide.
    {
        const Matrix rotate = Matrix::Translation(-10.0f, -10.0f) * Matrix::Rotation(45.0f) *
            Matrix::Translation(32.0f, 32.0f);
        const auto rect = cmm::gfx::MakeRect(0.0f, 0.0f, 20.0f, 20.0f);
        // 绘制目标路线：SetTransform + FillRectangle。
        // The drawing-target route: SetTransform + FillRectangle.
        record.Begin();
        record.surface.SetTransform(rotate);
        record.surface.FillRectangle(rect, white.get());
        record.surface.SetTransform(Matrix::Identity());
        const auto targetInstances = record.Instances();
        std::vector<std::uint8_t> targetPixels;
        CMM_EXPECT(gpu.Run(record.batch, targetPixels));
        // 批次路线：STATE_TRANSFORM + FILL_RECT，矩阵六个参数按 m11 m12 m21 m22 dx dy 给出。
        // The batch route: STATE_TRANSFORM + FILL_RECT, the six matrix parameters given as m11 m12 m21 m22 dx dy.
        CrimsonDrawCommand state[2]{};
        state[0].kind = CRIMSON_DRAW_STATE_TRANSFORM;
        state[0].state[0] = rotate.m11; state[0].state[1] = rotate.m12;
        state[0].state[2] = rotate.m21; state[0].state[3] = rotate.m22;
        state[0].state[4] = rotate.dx;  state[0].state[5] = rotate.dy;
        state[1].kind = CRIMSON_DRAW_FILL_RECT;
        state[1].left = 0.0f; state[1].top = 0.0f; state[1].right = 20.0f; state[1].bottom = 20.0f;
        state[1].color = {255, 255, 255, 255};
        record.Begin();
        CMM_EXPECT(record.batch.Append(state, 2));
        const auto batchInstances = record.Instances();
        std::vector<std::uint8_t> batchPixels;
        CMM_EXPECT(gpu.Run(record.batch, batchPixels));
        // 两条路线必须记录完全相同的实例，否则像素相同也只是巧合。
        // Both routes must record identical instances; matching pixels alone would be coincidence.
        CMM_EXPECT(batchInstances.size() == targetInstances.size());
        for (std::size_t i = 0; i < batchInstances.size(); ++i) {
            for (int k = 0; k < 4; ++k) {
                CMM_EXPECT(cmm::test::Near(batchInstances[i].bounds[k], targetInstances[i].bounds[k]));
                CMM_EXPECT(cmm::test::Near(batchInstances[i].params[k], targetInstances[i].params[k]));
                CMM_EXPECT(cmm::test::Near(batchInstances[i].color[k], targetInstances[i].color[k]));
                CMM_EXPECT(cmm::test::Near(batchInstances[i].clip[k], targetInstances[i].clip[k]));
            }
        }
        // 角点断言：菱形的上、右、下、左四个顶点，而不是包围框。
        // Corner assertions: the diamond's top, right, bottom and left vertices, not its bounding box.
        CMM_EXPECT(batchInstances.size() == 2);
        const auto& first = batchInstances[0];
        const auto& second = batchInstances[1];
        CMM_EXPECT(cmm::test::Near(first.params[0], 7.0f) && cmm::test::Near(second.params[0], 7.0f));
        CMM_EXPECT(cmm::test::Near(first.bounds[0], 32.0f) && cmm::test::Near(first.bounds[1], 17.858f));
        CMM_EXPECT(cmm::test::Near(first.bounds[2], 46.142f) && cmm::test::Near(first.bounds[3], 32.0f));
        CMM_EXPECT(cmm::test::Near(first.params[1], 32.0f) && cmm::test::Near(first.params[2], 46.142f));
        CMM_EXPECT(cmm::test::Near(second.bounds[0], 32.0f) && cmm::test::Near(second.bounds[1], 17.858f));
        CMM_EXPECT(cmm::test::Near(second.bounds[2], 32.0f) && cmm::test::Near(second.bounds[3], 46.142f));
        CMM_EXPECT(cmm::test::Near(second.params[1], 17.858f) && cmm::test::Near(second.params[2], 32.0f));
        CMM_EXPECT(batchPixels == targetPixels);
        CMM_EXPECT(Verify("batch rotated rect", batchPixels,
            {{32, 32, true}, {32, 22, true}, {21, 32, true}, {44, 44, false}, {20, 20, false}}));
    }

    // 8. 状态命令走批次：不透明度嵌套压栈相乘、弹出还原。两次 0.5 得到 0.25，因此中心像素的
    //    预乘值约为 64；弹出之后回到 1，第二个矩形必须实心。
    // 8. State commands through the batch: nested opacity pushes multiply and pops restore. Two pushes of 0.5 give
    //    0.25, so the centre pixel's premultiplied value is about 64; after the pops the opacity is back to 1 and the
    //    second rectangle must be solid.
    {
        CrimsonDrawCommand commands[7]{};
        commands[0].kind = CRIMSON_DRAW_STATE_OPACITY;
        commands[0].state[0] = 0.5f;
        commands[1].kind = CRIMSON_DRAW_STATE_OPACITY;
        commands[1].state[0] = 0.5f;
        commands[2].kind = CRIMSON_DRAW_FILL_RECT;
        commands[2].left = 8.0f; commands[2].top = 8.0f; commands[2].right = 56.0f; commands[2].bottom = 56.0f;
        commands[2].color = {255, 255, 255, 255};
        commands[3].kind = CRIMSON_DRAW_STATE_POP;
        commands[4].kind = CRIMSON_DRAW_STATE_POP;
        commands[5] = commands[2];
        commands[5].left = 8.0f; commands[5].top = 8.0f; commands[5].right = 24.0f; commands[5].bottom = 24.0f;
        commands[6].kind = CRIMSON_DRAW_STATE_POP;   // 空栈弹出被忽略，与 ABI 说明一致
        record.Begin();
        CMM_EXPECT(record.batch.Append(commands, 7));
        CMM_EXPECT(record.Instances().size() == 2);
        //实例级断言：alpha 是 0.25 与 1.0，而不是靠像素反推。
        // Instance-level assertion: the alphas are 0.25 and 1.0, not inferred back from pixels.
        CMM_EXPECT(cmm::test::Near(record.Instances()[0].color[3], 0.25f));
        CMM_EXPECT(cmm::test::Near(record.Instances()[1].color[3], 1.0f));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT(gpu.Run(record.batch, pixels));
        const auto* blended = SubmitTarget::At(pixels, 40, 40);
        const auto* solid = SubmitTarget::At(pixels, 16, 16);
        // 0.25 的 alpha 在 8 位目标上取整为 64，预乘通道同值；允许一个量化台阶的误差。
        // An alpha of 0.25 rounds to 64 on an 8-bit target, with the premultiplied channels equal; one quantisation
        // step of tolerance is allowed.
        if (blended[3] < 62 || blended[3] > 66 || blended[0] < 62 || blended[0] > 66 ||
            blended[1] < 62 || blended[1] > 66 || blended[2] < 62 || blended[2] > 66) {
            std::fprintf(stderr, "[FAIL] TestPathDraw nested opacity: centre bgra=%u,%u,%u,%u, wanted about 64\n",
                         blended[0], blended[1], blended[2], blended[3]);
            return 1;
        }
        CMM_EXPECT(solid[3] >= 250 && solid[0] >= 250);
        CMM_EXPECT(cmm::test::Near(record.batch.CurrentOpacity(), 1.0f));
        CMM_EXPECT(record.batch.CurrentTransform().IsIdentity());
    }

    std::printf("[PASS] TestPathDraw\n");
    return 0;
}
