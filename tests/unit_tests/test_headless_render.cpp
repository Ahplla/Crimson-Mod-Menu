// 文件用途：无设备参考光栅器的单元测试 —— 逐种实例类型断言采样像素，再断言图层解析路径的模糊、投影、
// 裁剪与回退行为，最后把整张设置页通过既有菜单代码路径渲染成图像并核对若干探针像素；
// 另提供一个命令行入口把任意页面导出为 PNG。
// File purpose: unit tests for the device-less reference rasterizer — assert sampled pixels for every instance
// kind, then assert the layer resolution path's blur, shadow, clipping and fallback behaviour, then render a
// whole settings page through the existing menu code path and check probe pixels. A command-line entry dumps any
// page to a PNG.
#include "cmm_headless_render.h"

#include "crimson_mod_menu.hpp"
#include "bridge/cmm_i18n.h"
#include "core/cmm_config.h"
#include "mod_discovery/cmm_registry.h"
#include "overlay/cmm_font_loader.h"
#include "overlay/cmm_overlay_assets.h"
#include "overlay/cmm_overlay_input.h"
#include "overlay/cmm_overlay_renderer.h"
#include "test_gfx_record.h"

#include <windows.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

// 断言宏：条件不成立时打印表达式与文件行号，并使当前测试函数返回 1（失败）
// Assertion macro: on failure prints the expression and file line, and makes the current test return 1 (failure)
#define HEADLESS_EXPECT(cond)                                                                 \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::fprintf(stderr, "Assertion failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
            return 1;                                                                         \
        }                                                                                     \
    } while (0)

namespace {

using cmm::rendering::FontStack;
using cmm::rendering::GpuDrawBatch;
using cmm::rendering::Point;
using cmm::rendering::Rect;
using cmm::test::GfxRecord;
using cmm::test::HeadlessTarget;
using cmm::test::LayerFilter;
using cmm::test::LayerSpec;

// 单实例测试一律用 64x64 目标，与既有的 WARP 像素测试尺寸一致，便于对照。
// Per-instance tests all use a 64x64 target, the size the existing WARP pixel tests use, so the two can be
// compared.
constexpr unsigned kSize = 64;

CrimsonColorRGBA Rgba(std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a) {
    return CrimsonColorRGBA{r, g, b, a};
}

// 单个通道比较，容差默认为 1，用于吸收 8 位取整差异。
// Compare one channel with a default tolerance of 1 to absorb 8-bit rounding.
bool ChannelNear(std::uint8_t actual, std::uint8_t expected, int tolerance = 1) {
    return std::abs(int(actual) - int(expected)) <= tolerance;
}

int TestPrimitiveKinds() {
    // kind 0 矩形：内部完全不透明，右边界放在半像素处以检验解析抗锯齿。
    // kind 0 rectangle: fully opaque inside, with the right edge on a half pixel to exercise the analytic edge.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Shape(Rect{4.0f, 4.0f, 24.5f, 24.0f}, Rgba(200, 100, 50, 255), 0.0f, 0.0f, 0.0f,
                                    nullptr));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(14, 14, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 50) && ChannelNear(pixel[1], 100) &&
                        ChannelNear(pixel[2], 200) && pixel[3] == 255);
        // 边界正好压在像素中心上，覆盖率应为一半。
        // The boundary sits exactly on a pixel centre, so coverage must be one half.
        HEADLESS_EXPECT(target.Sample(24, 14, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 25) && ChannelNear(pixel[1], 50) &&
                        ChannelNear(pixel[2], 100) && ChannelNear(pixel[3], 128));
        HEADLESS_EXPECT(target.Sample(25, 14, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // kind 0 圆角矩形：圆角外侧为空，正中不透明。
    // kind 0 rounded rectangle: empty outside the corner radius and opaque in the middle.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Shape(Rect{4.0f, 4.0f, 44.0f, 44.0f}, Rgba(10, 20, 30, 255), 0.0f, 0.0f, 8.0f,
                                    nullptr));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(5, 5, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
        HEADLESS_EXPECT(target.Sample(24, 24, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 30) && ChannelNear(pixel[1], 20) &&
                        ChannelNear(pixel[2], 10) && pixel[3] == 255);
    }

    // kind 1 椭圆：包围框四角在椭圆外，中心不透明，左顶点内侧接近满覆盖。
    // kind 1 ellipse: the box corners fall outside the ellipse, the centre stays opaque and the pixel just
    // inside the left vertex is nearly fully covered.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Shape(Rect{4.0f, 4.0f, 44.0f, 44.0f}, Rgba(90, 180, 30, 255), 1.0f, 0.0f, 0.0f,
                                    nullptr));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(5, 5, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
        HEADLESS_EXPECT(target.Sample(24, 24, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 30) && ChannelNear(pixel[1], 180) &&
                        ChannelNear(pixel[2], 90) && pixel[3] == 255);
        HEADLESS_EXPECT(target.Sample(4, 24, pixel));
        HEADLESS_EXPECT(pixel[3] > 240);
    }

    // kind 2 线段：三像素线宽的两条边都落在半像素处，因此两条边各有一个半覆盖像素。
    // kind 2 segment: both edges of a three pixel stroke land on half pixels, so each edge has one half pixel.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Shape(Rect{4.0f, 32.0f, 60.0f, 32.0f}, Rgba(255, 255, 255, 255), 2.0f, 3.0f, 0.0f,
                                    nullptr));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(30, 32, pixel));
        HEADLESS_EXPECT(pixel[3] == 255);
        HEADLESS_EXPECT(target.Sample(30, 30, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[3], 128));
        HEADLESS_EXPECT(target.Sample(30, 29, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
        // 端点之外没有圆头端帽：kind 2 只是线段本身。
        // There is no round cap beyond the endpoints: kind 2 is the segment itself.
        HEADLESS_EXPECT(target.Sample(1, 32, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // 裁剪矩形：裁剪框内的像素照常绘制，框外的像素完全不写入。
    // Clip rectangle: pixels inside the box are drawn as usual and pixels outside are never written.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        const Rect clip{0.0f, 0.0f, 32.0f, 64.0f};
        HEADLESS_EXPECT(batch.Shape(Rect{0.0f, 0.0f, 64.0f, 64.0f}, Rgba(40, 60, 80, 255), 0.0f, 0.0f, 0.0f,
                                    &clip));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(10, 10, pixel));
        HEADLESS_EXPECT(pixel[3] == 255);
        HEADLESS_EXPECT(target.Sample(31, 10, pixel));
        HEADLESS_EXPECT(pixel[3] == 255);
        HEADLESS_EXPECT(target.Sample(32, 10, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // 累计 alpha：两个半透明矩形，结果必须等于预乘的 source-over 叠加。
    // Accumulated alpha: two translucent rectangles must equal premultiplied source-over compositing.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Shape(Rect{0.0f, 0.0f, 32.0f, 64.0f}, Rgba(255, 0, 0, 255), 0.0f, 0.0f, 0.0f,
                                    nullptr));
        HEADLESS_EXPECT(batch.Shape(Rect{16.0f, 0.0f, 48.0f, 64.0f}, Rgba(0, 0, 255, 128), 0.0f, 0.0f, 0.0f,
                                    nullptr));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        // 蓝层以 alpha 128 覆盖在红色之上：蓝 = 128，红保留 255 * (1 - 128/255) ≈ 127。
        // The blue layer covers red at alpha 128: blue stays 128 and red keeps 255 * (1 - 128/255), about 127.
        HEADLESS_EXPECT(target.Sample(24, 10, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 128) && ChannelNear(pixel[1], 0) &&
                        ChannelNear(pixel[2], 127) && pixel[3] == 255);
        // 只有第一层覆盖的像素保持原色。
        // A pixel covered by the first rectangle alone keeps its own colour.
        HEADLESS_EXPECT(target.Sample(8, 10, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 0) && ChannelNear(pixel[2], 255) && pixel[3] == 255);
    }
    std::printf("[PASS] HeadlessRenderPrimitiveKinds\n");
    return 0;
}

int TestAppendRollbackKeepsPriorClip() {
    GpuDrawBatch batch;
    batch.Begin(nullptr);

    CrimsonDrawCommand clip{};
    clip.kind = CRIMSON_DRAW_STATE_CLIP;
    clip.left = 8.0f;
    clip.top = 9.0f;
    clip.right = 48.0f;
    clip.bottom = 49.0f;
    HEADLESS_EXPECT(batch.Append(&clip, 1));

    CrimsonDrawCommand rejected[2]{};
    rejected[0].kind = CRIMSON_DRAW_STATE_POP;
    rejected[1].kind = CRIMSON_DRAW_BGRA;
    HEADLESS_EXPECT(!batch.Append(rejected, 2));

    CrimsonDrawCommand draw{};
    draw.kind = CRIMSON_DRAW_FILL_RECT;
    draw.left = 0.0f;
    draw.top = 0.0f;
    draw.right = 56.0f;
    draw.bottom = 56.0f;
    draw.color = Rgba(255, 255, 255, 255);
    HEADLESS_EXPECT(batch.Append(&draw, 1));
    HEADLESS_EXPECT(batch.Instances().size() == 1);
    const auto& clipped = batch.Instances().front();
    HEADLESS_EXPECT(clipped.clip[0] == 8.0f && clipped.clip[1] == 9.0f &&
                    clipped.clip[2] == 48.0f && clipped.clip[3] == 49.0f);

    CrimsonDrawCommand popAndDraw[2]{};
    popAndDraw[0].kind = CRIMSON_DRAW_STATE_POP;
    popAndDraw[1] = draw;
    HEADLESS_EXPECT(batch.Append(popAndDraw, 2));
    HEADLESS_EXPECT(batch.Instances().size() == 2);
    const auto& unclipped = batch.Instances().back();
    HEADLESS_EXPECT(unclipped.clip[0] == 0.0f && unclipped.clip[1] == 0.0f &&
                    unclipped.clip[2] == 0.0f && unclipped.clip[3] == 0.0f);
    return 0;
}

int TestEllipseClipNestingAndRollback() {
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    CrimsonDrawCommand commands[3]{};
    commands[0].kind = CRIMSON_DRAW_STATE_CLIP;
    commands[0].left = 8.0f; commands[0].top = 8.0f;
    commands[0].right = 56.0f; commands[0].bottom = 56.0f;
    commands[1].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
    commands[1].left = 8.0f; commands[1].top = 8.0f;
    commands[1].right = 56.0f; commands[1].bottom = 56.0f;
    commands[2].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
    commands[2].left = 16.0f; commands[2].top = 16.0f;
    commands[2].right = 48.0f; commands[2].bottom = 48.0f;
    HEADLESS_EXPECT(batch.Append(commands, 3));

    CrimsonDrawCommand draw{};
    draw.kind = CRIMSON_DRAW_FILL_RECT;
    draw.left = 0.0f; draw.top = 0.0f; draw.right = 64.0f; draw.bottom = 64.0f;
    draw.color = Rgba(240, 80, 20, 255);
    HEADLESS_EXPECT(batch.Append(&draw, 1));
    HEADLESS_EXPECT(batch.Instances().size() == 1);
    HEADLESS_EXPECT(batch.Instances()[0].clipDescriptorCount == 2);
    HEADLESS_EXPECT(batch.ClipDescriptors()[0].kind == 1 && batch.ClipDescriptors()[1].kind == 1);

    HeadlessTarget target;
    target.Resize(kSize, kSize);
    HEADLESS_EXPECT(target.Draw(batch));
    std::uint8_t pixel[4]{};
    HEADLESS_EXPECT(target.Sample(32, 32, pixel) && pixel[3] == 255);
    HEADLESS_EXPECT(target.Sample(17, 17, pixel) && pixel[3] == 0);
    HEADLESS_EXPECT(target.Sample(10, 32, pixel) && pixel[3] == 0);

    CrimsonDrawCommand overflow[CRIMSON_MAX_CLIP_DEPTH + 1]{};
    for (unsigned i = 0; i < CRIMSON_MAX_CLIP_DEPTH + 1; ++i) {
        overflow[i].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
        overflow[i].left = 1.0f; overflow[i].top = 1.0f;
        overflow[i].right = 63.0f; overflow[i].bottom = 63.0f;
    }
    HEADLESS_EXPECT(!batch.Append(overflow, CRIMSON_MAX_CLIP_DEPTH + 1));
    CrimsonDrawCommand pop = {};
    pop.kind = CRIMSON_DRAW_STATE_POP;
    HEADLESS_EXPECT(batch.Append(&pop, 1));
    HEADLESS_EXPECT(batch.Append(&draw, 1));
    // 拒绝整批必须不留痕迹：回滚把裁剪栈与描述符表都还原成溢出之前的三个状态（矩形 + 两个椭圆），
    // 因此这次弹出只去掉最上面的椭圆，剩下矩形与第一个椭圆，只有一个形状描述符。
    // A rejected batch must leave no trace: rollback restores both the clip stack and the descriptor table to
    // the three states from before the overflow (a rectangle plus two ellipses), so this pop only drops the
    // topmost ellipse and one shape descriptor remains.
    HEADLESS_EXPECT(batch.Instances().back().clipDescriptorCount == 1);
    const CrimsonPathPoint shortPath[]{{0.0f, 0.0f}, {1.0f, 1.0f}};
    CrimsonDrawCommand rollback[2]{};
    rollback[0].kind = CRIMSON_DRAW_STATE_POP;
    rollback[1].kind = CRIMSON_DRAW_STATE_CLIP_PATH;
    rollback[1].left = 0.0f; rollback[1].top = 0.0f;
    rollback[1].right = 1.0f; rollback[1].bottom = 1.0f;
    rollback[1].path_points = shortPath;
    rollback[1].path_point_count = 2;
    HEADLESS_EXPECT(!batch.Append(rollback, 2));
    HEADLESS_EXPECT(batch.Append(&draw, 1));
    HEADLESS_EXPECT(batch.Instances().back().clipDescriptorCount == 1);

    GpuDrawBatch edgeBatch;
    edgeBatch.Begin(nullptr);
    CrimsonDrawCommand edgeCommands[2]{};
    edgeCommands[0].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
    edgeCommands[0].left = 8.5f; edgeCommands[0].top = 8.5f;
    edgeCommands[0].right = 56.5f; edgeCommands[0].bottom = 56.5f;
    edgeCommands[1] = draw;
    HEADLESS_EXPECT(edgeBatch.Append(edgeCommands, 2));
    HeadlessTarget edgeTarget;
    edgeTarget.Resize(kSize, kSize);
    HEADLESS_EXPECT(edgeTarget.Draw(edgeBatch));
    HEADLESS_EXPECT(edgeTarget.Sample(8, 32, pixel));
    HEADLESS_EXPECT(pixel[3] >= 127 && pixel[3] <= 128);
    HEADLESS_EXPECT(edgeTarget.Sample(7, 32, pixel) && pixel[3] == 0);

    GpuDrawBatch pathBatch;
    pathBatch.Begin(nullptr);
    CrimsonPathPoint triangle[]{{8.5f, 8.5f}, {56.5f, 8.5f}, {32.5f, 56.5f}};
    CrimsonDrawCommand pathCommands[2]{};
    pathCommands[0].kind = CRIMSON_DRAW_STATE_CLIP_PATH;
    pathCommands[0].left = 8.5f; pathCommands[0].top = 8.5f;
    pathCommands[0].right = 56.5f; pathCommands[0].bottom = 56.5f;
    pathCommands[0].path_points = triangle;
    pathCommands[0].path_point_count = 3;
    pathCommands[1] = draw;
    HEADLESS_EXPECT(pathBatch.Append(pathCommands, 2));
    HEADLESS_EXPECT(pathBatch.Instances()[0].clipDescriptorCount == 1);
    HEADLESS_EXPECT(pathBatch.ClipDescriptors()[0].kind == 2 && pathBatch.ClipPathVertices().size() == 3);
    HeadlessTarget pathTarget;
    pathTarget.Resize(kSize, kSize);
    HEADLESS_EXPECT(pathTarget.Draw(pathBatch));
    HEADLESS_EXPECT(pathTarget.Sample(32, 20, pixel) && pixel[3] == 255);
    HEADLESS_EXPECT(pathTarget.Sample(12, 50, pixel) && pixel[3] == 0);
    return 0;
}

int TestDrawListClipScopes() {
    crimson::DrawList list;
    const crimson::Point polygon[]{{4.0f, 4.0f}, {60.0f, 4.0f}, {32.0f, 60.0f}};
    {
        auto clip = list.ClipPath(polygon, 3);
        HEADLESS_EXPECT(clip.Active());
        list.Rect({0.0f, 0.0f}, {64.0f, 64.0f}, crimson::Paint{Rgba(1, 2, 3, 255), 0.0f});
    }
    HEADLESS_EXPECT(list.Size() == 3);
    HEADLESS_EXPECT(list.At(0).kind == CRIMSON_DRAW_STATE_CLIP_PATH);
    HEADLESS_EXPECT(list.At(0).path_point_count == 3);
    HEADLESS_EXPECT(list.At(2).kind == CRIMSON_DRAW_STATE_POP);
    const crimson::Point invalid[]{{0.0f, 0.0f}, {1.0f, 1.0f}};
    auto rejected = list.ClipPath(invalid, 2);
    HEADLESS_EXPECT(!rejected.Active() && list.Size() == 3);
    return 0;
}

// 图像辅助函数必须生成可检查的四边形网格，并在圆角图像结束后恢复裁剪状态。
// Image helpers must emit an inspectable quad mesh and restore clipping after rounded image submission.
int TestDrawListImageQuadAndRoundedImage() {
    crimson::Surface image(8, 6);
    image.Clear(Rgba(40, 80, 120, 255));
    crimson::DrawList list;
    const std::array<crimson::Point, 4> corners{{{10.0f, 12.0f}, {50.0f, 8.0f}, {54.0f, 42.0f}, {14.0f, 46.0f}}};
    HEADLESS_EXPECT(list.ImageQuad(corners, image, crimson::Paint{}, {2.0f, 1.0f}, {6.0f, 5.0f}));
    const auto& quad = list.At(0);
    HEADLESS_EXPECT(quad.kind == CRIMSON_DRAW_MESH && quad.mesh_vertex_count == 4 && quad.mesh_index_count == 6);
    HEADLESS_EXPECT(std::fabs(quad.mesh_vertices[0].u - 0.25f) < 0.0001f);
    HEADLESS_EXPECT(std::fabs(quad.mesh_vertices[0].v - (1.0f / 6.0f)) < 0.0001f);
    const auto beforeInvalid = list.Size();
    const std::array<crimson::Point, 4> invalid{{{0, 0}, {1, 0}, {1, 1}, {NAN, 1}}};
    HEADLESS_EXPECT(!list.ImageQuad(invalid, image, crimson::Paint{}));
    HEADLESS_EXPECT(list.Size() == beforeInvalid);

    list.Clear();
    HEADLESS_EXPECT(list.RoundedImage({4.0f, 5.0f}, {44.0f, 35.0f}, image, 6.0f));
    HEADLESS_EXPECT(list.Size() == 3);
    HEADLESS_EXPECT(list.At(0).kind == CRIMSON_DRAW_STATE_CLIP_PATH && list.At(0).path_point_count == 24);
    HEADLESS_EXPECT(list.At(1).kind == CRIMSON_DRAW_BGRA);
    HEADLESS_EXPECT(list.At(2).kind == CRIMSON_DRAW_STATE_POP);
    const auto beforeBadRadius = list.Size();
    HEADLESS_EXPECT(!list.RoundedImage({4.0f, 5.0f}, {44.0f, 35.0f}, image, -1.0f));
    HEADLESS_EXPECT(list.Size() == beforeBadRadius);
    return 0;
}

int TestCpuSurfaceAlphaMask() {
    crimson::Surface image(3, 1);
    crimson::Surface mask(2, 1);
    image.Clear({255, 40, 20, 255});
    mask.Clear({255, 255, 255, 128});
    image.Mask(mask, 1, 0);
    const auto* pixels = image.Data();
    HEADLESS_EXPECT(pixels[3] == 0 && pixels[7] == 128 && pixels[11] == 128);
    // 遮罩按预乘语义缩放颜色通道：一半的 alpha 把 G 从 40 压到 20，把 R 从 255 压到 128，
    // 遮罩之外的像素三个通道全为零。
    // The mask scales colour channels premultiplied: half alpha takes G from 40 down to 20 and R from 255 down to
    // 128, while the pixel outside the mask has all three channels at zero.
    HEADLESS_EXPECT(pixels[0] == 0 && pixels[1] == 0 && pixels[2] == 0);
    // 缓冲是 BGRA：蓝色从 20 减半到 10，绿色从 40 减半到 20，红色从 255 减半到 128。
    // The buffer is BGRA: blue halves from 20 to 10, green halves from 40 to 20 and red halves from 255 to 128.
    HEADLESS_EXPECT(std::abs(int(pixels[4]) - 10) <= 1 && std::abs(int(pixels[5]) - 20) <= 1 &&
                    std::abs(int(pixels[6]) - 128) <= 1);
    HEADLESS_EXPECT(pixels[8] > 0);
    image.Mask(image);
    return 0;
}

int TestPaintBlendAndGradientOptions() {
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    CrimsonDrawCommand command{};
    command.kind = CRIMSON_DRAW_FILL_RECT;
    command.left = 1.0f;
    command.top = 2.0f;
    command.right = 20.0f;
    command.bottom = 21.0f;
    command.color = Rgba(255, 128, 32, 192);
    CrimsonDrawPaint paint{};
    paint.struct_size = sizeof(paint);
    command.paint = &paint;
    for (int mode = CRIMSON_BLEND_NORMAL; mode <= CRIMSON_BLEND_MAX; ++mode) {
        paint.blend_mode = mode;
        HEADLESS_EXPECT(batch.Append(&command, 1));
        HEADLESS_EXPECT(static_cast<int>(batch.Instances().back().params[3]) == mode);
    }
    const auto priorCount = batch.Instances().size();
    paint.blend_mode = CRIMSON_BLEND_MAX + 1;
    HEADLESS_EXPECT(!batch.Append(&command, 1));
    HEADLESS_EXPECT(batch.Instances().size() == priorCount);

    command.kind = CRIMSON_DRAW_FILL_RECT_GRADIENT;
    command.color_secondary = Rgba(0, 64, 255, 64);
    paint.blend_mode = CRIMSON_BLEND_NORMAL;
    for (int gradient = CRIMSON_GRADIENT_AXIS; gradient <= CRIMSON_GRADIENT_CONIC; ++gradient) {
        for (int tiling = CRIMSON_GRADIENT_CLAMP; tiling <= CRIMSON_GRADIENT_MIRROR; ++tiling) {
            paint.gradient_mode = gradient;
            paint.gradient_tiling = tiling;
            paint.gradient_angle = 0.35f;
            paint.gradient_repeat_scale = 2.0f;
            paint.gradient_repeat_offset = 0.25f;
            HEADLESS_EXPECT(batch.Append(&command, 1));
            const auto& instance = batch.Instances().back();
            HEADLESS_EXPECT(static_cast<int>(instance.uvBasis[0]) == gradient);
            HEADLESS_EXPECT(std::fabs(instance.uvBasis[1] - 0.35f) < 0.0001f);
            HEADLESS_EXPECT(std::fabs(instance.uvBasis[2] - (tiling == CRIMSON_GRADIENT_MIRROR ? -2.0f :
                                                               tiling == CRIMSON_GRADIENT_REPEAT ? 2.0f : 0.0f)) < 0.0001f);
            HEADLESS_EXPECT(std::fabs(instance.uvBasis[3] - 0.25f) < 0.0001f);
        }
    }
    const auto gradientCount = batch.Instances().size();
    paint.gradient_mode = CRIMSON_GRADIENT_CONIC + 1;
    HEADLESS_EXPECT(!batch.Append(&command, 1));
    HEADLESS_EXPECT(batch.Instances().size() == gradientCount);
    return 0;
}

// 绘制列表复制与移动后，样式、图层和滤镜仍须指向各自列表拥有的数据。
// After copying or moving a draw list, paints, layers and filters must still point to data owned by that list.
int TestDrawListOwnedPaintPointers() {
    crimson::DrawList source;
    crimson::Paint paint{};
    paint.color = Rgba(80, 120, 200, 255);
    paint.blend = crimson::Blend::Multiply;
    source.Rect({1.0f, 2.0f}, {20.0f, 24.0f}, paint, 3.0f);
    {
        auto layer = source.Layer({0.0f, 0.0f}, {32.0f, 32.0f}, 0.75f,
                                  {crimson::LayerFilter::Blur(3.0f)});
        crimson::Paint fill{};
        fill.color = Rgba(255, 255, 255, 255);
        source.Rect({2.0f, 3.0f}, {12.0f, 13.0f}, fill);
    }
    const auto& original = source.Commands();
    HEADLESS_EXPECT(original.size() == 4);
    HEADLESS_EXPECT(original[0].paint && original[1].paint && original[1].paint->layer);
    HEADLESS_EXPECT(original[1].paint->layer->filter_count == 1);
    HEADLESS_EXPECT(original[1].paint->layer->filters[0].kind == CRIMSON_LAYER_BLUR);

    crimson::DrawList copied(source);
    const auto& copy = copied.Commands();
    HEADLESS_EXPECT(copy[0].paint && copy[0].paint != original[0].paint);
    HEADLESS_EXPECT(copy[1].paint && copy[1].paint != original[1].paint && copy[1].paint->layer);
    HEADLESS_EXPECT(copy[1].paint->layer != original[1].paint->layer);
    HEADLESS_EXPECT(copy[1].paint->layer->filters != original[1].paint->layer->filters);
    HEADLESS_EXPECT(copy[1].paint->layer->filters[0].kind == CRIMSON_LAYER_BLUR);

    crimson::DrawList moved(std::move(copied));
    const auto& move = moved.Commands();
    HEADLESS_EXPECT(move[0].paint && move[1].paint && move[1].paint->layer);
    HEADLESS_EXPECT(move[1].paint->layer->filter_count == 1);
    HEADLESS_EXPECT(move[1].paint->layer->filters[0].kind == CRIMSON_LAYER_BLUR);
    return 0;
}

int TestAtlasGradientAndUiBitmapKinds() {
    // kind 3 图集图像：左半红右半蓝，检验 UV 方向、图集块取址与目标框映射。
    // kind 3 atlas image: red on the left and blue on the right, verifying UV direction, block addressing and
    // the destination mapping.
    {
        std::vector<std::uint8_t> pixels(4 * 4 * 4, 0);
        for (unsigned y = 0; y < 4; ++y) {
            for (unsigned x = 0; x < 4; ++x) {
                auto* pixel = pixels.data() + (static_cast<std::size_t>(y) * 4 + x) * 4;
                if (x < 2) {
                    pixel[0] = 0; pixel[1] = 0; pixel[2] = 255; pixel[3] = 255;
                } else {
                    pixel[0] = 255; pixel[1] = 0; pixel[2] = 0; pixel[3] = 255;
                }
            }
        }
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_BGRA;
        command.left = 8.0f;
        command.top = 8.0f;
        command.right = 56.0f;
        command.bottom = 56.0f;
        command.pixels = pixels.data();
        command.pixel_width = 4;
        command.pixel_height = 4;
        command.stride = 16;
        command.byte_count = static_cast<std::uint32_t>(pixels.size());
        HEADLESS_EXPECT(batch.Append(&command, 1));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(12, 32, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[2], 255, 4) && ChannelNear(pixel[0], 0, 4) && pixel[3] == 255);
        HEADLESS_EXPECT(target.Sample(52, 32, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 255, 4) && ChannelNear(pixel[2], 0, 4) && pixel[3] == 255);
        // 目标框之外仍然完全为空：kind 3 不带外扩，像素中心不在框内就不着色。
        // Outside the destination the buffer stays empty: kind 3 is not padded, so a pixel centre outside the
        // box is never shaded.
        HEADLESS_EXPECT(target.Sample(4, 4, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // kind 5 渐变：水平方向从红到蓝，两端与中线逐像素核对插值方向。
    // kind 5 gradient: red to blue along the horizontal axis, checking the interpolation direction at both ends
    // and at the midline.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Gradient(0.0f, 0.0f, 64.0f, 64.0f, Rgba(255, 0, 0, 255), Rgba(0, 0, 255, 255),
                                       false));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(0, 32, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[2], 253, 2) && ChannelNear(pixel[0], 2, 2));
        HEADLESS_EXPECT(target.Sample(63, 32, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 253, 2) && ChannelNear(pixel[2], 2, 2));
        // 中线两侧的取值必须跨过一半，方向不能反。
        // The two pixels straddling the midline must cross one half, so the axis cannot be reversed.
        HEADLESS_EXPECT(target.Sample(31, 5, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[2], 130, 2));
        HEADLESS_EXPECT(target.Sample(32, 5, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[2], 126, 2));
        // 同一列在垂直方向上完全一致，说明轴向确实是水平。
        // The same column matches across the vertical axis, proving the gradient really runs horizontally.
        std::uint8_t second[4]{};
        HEADLESS_EXPECT(target.Sample(31, 55, second));
        HEADLESS_EXPECT(target.Sample(31, 5, pixel));
        HEADLESS_EXPECT(std::memcmp(pixel, second, 4) == 0);
    }

    // kind 5 垂直渐变：轴向参数为真时沿 Y 插值。
    // kind 5 vertical gradient: a true axis flag interpolates along Y.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Gradient(0.0f, 0.0f, 64.0f, 64.0f, Rgba(255, 0, 0, 255), Rgba(0, 0, 255, 255),
                                       true));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(32, 0, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[2], 253, 2) && ChannelNear(pixel[0], 2, 2));
        HEADLESS_EXPECT(target.Sample(32, 63, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], 253, 2) && ChannelNear(pixel[2], 2, 2));
        HEADLESS_EXPECT(target.Sample(3, 31, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[2], 130, 2));
    }

    // kind 6 常驻界面位图：1x1 预乘位图铺满目标，白色着色下输出就等于位图本身，乘算着色按通道缩放。
    // kind 6 resident UI bitmap: a 1x1 premultiplied bitmap over the whole target reproduces the bitmap under a
    // white tint, and a colour tint scales the channels.
    {
        std::vector<std::uint8_t> bitmap{64, 32, 128, 128};
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.AddUiBitmap(0xC0FFEEull, bitmap.data(), 1, 1, 4, 1));
        HEADLESS_EXPECT(batch.UiQuad(0xC0FFEEull, 0.0f, 0.0f, 64.0f, 64.0f, Rect{0.0f, 0.0f, 1.0f, 1.0f},
                                    Rgba(255, 255, 255, 255), Rect{0.0f, 0.0f, 64.0f, 64.0f}));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(32, 32, pixel));
        std::printf("[PROBE] ui bitmap 1x1 white tint bgra=%u,%u,%u,%u\n", pixel[0], pixel[1], pixel[2], pixel[3]);
        HEADLESS_EXPECT(std::memcmp(pixel, bitmap.data(), 4) == 0);
        HEADLESS_EXPECT(target.Sample(63, 63, pixel));
        HEADLESS_EXPECT(std::memcmp(pixel, bitmap.data(), 4) == 0);

        // 着色乘算：绿色分量减半后输出同样减半，alpha 不变。
        // Tint multiplication: halving the green channel halves it in the output while alpha stays put.
        HeadlessTarget tinted;
        tinted.Resize(kSize, kSize);
        GpuDrawBatch second;
        second.Begin(nullptr);
        HEADLESS_EXPECT(second.AddUiBitmap(0xC0FFEFull, bitmap.data(), 1, 1, 4, 1));
        HEADLESS_EXPECT(second.UiQuad(0xC0FFEFull, 0.0f, 0.0f, 64.0f, 64.0f, Rect{0.0f, 0.0f, 1.0f, 1.0f},
                                     Rgba(255, 128, 255, 255), Rect{0.0f, 0.0f, 64.0f, 64.0f}));
        HEADLESS_EXPECT(tinted.Draw(second));
        HEADLESS_EXPECT(tinted.Sample(32, 32, pixel));
        std::printf("[PROBE] ui bitmap 1x1 green halved bgra=%u,%u,%u,%u\n", pixel[0], pixel[1], pixel[2],
                    pixel[3]);
        HEADLESS_EXPECT(pixel[3] == 128);
        HEADLESS_EXPECT(std::abs(int(pixel[0]) * 2 - int(pixel[3])) <= 3);
        HEADLESS_EXPECT(std::abs(int(pixel[1]) * 8 - int(pixel[3])) <= 3);
        HEADLESS_EXPECT(std::abs(int(pixel[2]) - int(pixel[3])) <= 3);
    }
    {
        // 整图拉伸和裁剪后的平铺都必须保持边缘颜色。
        // Stretch the full bitmap and tile it with partial tiles at both ends.
        GfxRecord record;
        record.Attach(kSize, kSize);
        const std::uint8_t red[]{0, 0, 255, 255};
        const std::uint8_t blue[]{255, 0, 0, 255};
        cmm::gfx::Bitmap* raw = nullptr;
        HEADLESS_EXPECT(record.surface.CreateBitmapFromPixels(red, 1, 1, 4, &raw));
        cmm::gfx::BitmapHolder bitmap(raw);
        record.surface.DrawBitmap(bitmap.get(), {0, 0, 64, 32});
        cmm::gfx::Brush* brushRaw = nullptr;
        HEADLESS_EXPECT(record.surface.CreateBitmapBrush(bitmap.get(), &brushRaw));
        cmm::gfx::BrushHolder brush(brushRaw);
        auto transform = cmm::gfx::Matrix::Scale(11, 9);
        transform.dx = 3;
        transform.dy = -2;
        brush->SetTransform(transform);
        record.surface.FillRectangle({0, 32, 64, 64}, brush.get());
        HEADLESS_EXPECT(record.batch.AddUiBitmap(0xC0FFEEull, blue, 1, 1, 4, 1));
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        HEADLESS_EXPECT(target.Draw(record.batch));
        for (std::size_t i = 0; i < target.Pixels().size(); i += 4)
            HEADLESS_EXPECT(std::memcmp(target.Pixels().data() + i, red, 4) == 0);
    }
    {
        // 裁剪不能改变原图内部的线性插值。
        // A fractional crop must preserve interpolation between texels in the same bitmap.
        const std::uint8_t pair[]{0, 0, 255, 255, 255, 0, 0, 255};
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.AddUiBitmap(1, pair, 2, 1, 8, 1));
        HEADLESS_EXPECT(batch.UiQuad(1, 0, 0, 2, 1, {0.75f, 0, 1.25f, 1},
                                     Rgba(255, 255, 255, 255), {0, 0, 2, 1}));
        HeadlessTarget target;
        target.Resize(2, 1);
        HEADLESS_EXPECT(target.Draw(batch));
        const auto& pixels = target.Pixels();
        HEADLESS_EXPECT(ChannelNear(pixels[0], 96) && ChannelNear(pixels[2], 159));
        HEADLESS_EXPECT(ChannelNear(pixels[4], 159) && ChannelNear(pixels[6], 96));
    }
    std::printf("[PASS] HeadlessRenderAtlasGradientAndUiBitmapKinds\n");
    return 0;
}

int TestRotatedBitmapKind() {
    // kind 6 旋转位图：八乘八位图（左半红、右半绿）旋转四十五度画成二十像素的方块，
    // 四边形由实例的基底重建，因此断言直接跟着着色器的几何走。颜色通道的判据才是朝向的依据：
    // 若 uv 斜坡被翻转，红绿两半会落到另一条对角线上，测试立刻失败。
    // kind 6 rotated bitmap: an eight by eight bitmap (red left half, green right half) drawn as a twenty pixel
    // square rotated by forty-five degrees. The quad is rebuilt from the instance's basis, so the assertions follow
    // the shader's geometry. The colour channels are what pins the orientation: a flipped uv ramp would put red and
    // green on the other diagonal and fail at once.
    std::vector<std::uint8_t> bitmap(8 * 8 * 4, 0);
    for (unsigned y = 0; y < 8; ++y) {
        for (unsigned x = 0; x < 8; ++x) {
            auto* pixel = bitmap.data() + (static_cast<std::size_t>(y) * 8 + x) * 4;
            if (x < 4) {
                pixel[0] = 0; pixel[1] = 0; pixel[2] = 255; pixel[3] = 255;      // 红
                // red
            } else {
                pixel[0] = 0; pixel[1] = 255; pixel[2] = 0; pixel[3] = 255;      // 绿
                // green
            }
        }
    }
    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    HEADLESS_EXPECT(batch.AddUiBitmap(0xB1757ull, bitmap.data(), 8, 8, 32, 1));

    // 二十像素方块的四个角绕中心 (32,32) 旋转四十五度：顶点落在菱形上。
    // The four corners of a twenty pixel square rotated by forty-five degrees about its centre (32,32) land on a
    // diamond.
    constexpr float kCentre = 32.0f;
    constexpr float kHalf = 10.0f;
    constexpr float kCos = 0.70710678f;
    const auto rotated = [&](float x, float y) {
        return Point{kCentre + x * kCos - y * kCos, kCentre + x * kCos + y * kCos};
    };
    const Point topLeft = rotated(-kHalf, -kHalf);
    const Point topRight = rotated(kHalf, -kHalf);
    const Point bottomRight = rotated(kHalf, kHalf);
    const Point bottomLeft = rotated(-kHalf, kHalf);
    HEADLESS_EXPECT(batch.UiQuadCorners(0xB1757ull, topLeft, topRight, bottomRight, bottomLeft,
                                        Rect{0.0f, 0.0f, 8.0f, 8.0f}, Rgba(255, 255, 255, 255),
                                        Rect{0.0f, 0.0f, 64.0f, 64.0f}));
    HEADLESS_EXPECT(batch.AcceptedAll());
    HEADLESS_EXPECT(batch.Instances().size() == 1);
    const auto& instance = batch.Instances().back();
    HEADLESS_EXPECT(instance.params[0] == 6.0f);
    // 基底必须非零，否则走的还是轴对齐路径，这个测试就没有意义。
    // The basis must be nonzero, otherwise the axis-aligned path runs and this test proves nothing.
    const float basisEnergy = instance.uvBasis[0] * instance.uvBasis[0] + instance.uvBasis[1] * instance.uvBasis[1] +
                              instance.uvBasis[2] * instance.uvBasis[2] + instance.uvBasis[3] * instance.uvBasis[3];
    HEADLESS_EXPECT(basisEnergy > 1.0f);

    HEADLESS_EXPECT(target.Draw(batch));
    std::uint8_t pixel[4]{};

    // 着色器重建的四个顶点：原点、原点加两条边。
    // The four vertices the shader rebuilds: the origin and the origin plus the two edges.
    const float originX = instance.bounds[0];
    const float originY = instance.bounds[1];
    const float edgeUx = instance.uvBasis[0];
    const float edgeUy = instance.uvBasis[1];
    const float edgeVx = instance.uvBasis[2];
    const float edgeVy = instance.uvBasis[3];
    const float vertexX[4]{originX, originX + edgeUx, originX + edgeUx + edgeVx, originX + edgeVx};
    const float vertexY[4]{originY, originY + edgeUy, originY + edgeUy + edgeVy, originY + edgeVy};
    float centreX = 0.0f, centreY = 0.0f;
    for (int i = 0; i < 4; ++i) {
        centreX += vertexX[i] * 0.25f;
        centreY += vertexY[i] * 0.25f;
    }
    // 每个顶点朝中心收 0.22 倍，落点仍在四边形内部。
    // Pull each vertex a fifth of the way towards the centre so the sample lands inside the quad.
    for (int i = 0; i < 4; ++i) {
        const float sampleX = vertexX[i] + (centreX - vertexX[i]) * 0.22f;
        const float sampleY = vertexY[i] + (centreY - vertexY[i]) * 0.22f;
        const auto px = static_cast<unsigned>(std::floor(sampleX));
        const auto py = static_cast<unsigned>(std::floor(sampleY));
        HEADLESS_EXPECT(target.Sample(px, py, pixel));
        HEADLESS_EXPECT(pixel[3] == 255);
    }

    // 四边形自身包围框的四个角不落笔：旋转后的方块是菱形，包围框四角在被画区域之外。
    // The four corners of the quad's own bounding box stay empty: the rotated square is a diamond, so the box
    // corners sit outside the painted area.
    float minX = vertexX[0], maxX = vertexX[0], minY = vertexY[0], maxY = vertexY[0];
    for (int i = 1; i < 4; ++i) {
        minX = (std::min)(minX, vertexX[i]);
        maxX = (std::max)(maxX, vertexX[i]);
        minY = (std::min)(minY, vertexY[i]);
        maxY = (std::max)(maxY, vertexY[i]);
    }
    const float boxX[4]{minX, maxX, maxX, minX};
    const float boxY[4]{minY, minY, maxY, maxY};
    for (int i = 0; i < 4; ++i) {
        // 像素中心落在包围框角上，菱形在该处离边界还有约三像素。
        // The pixel centre sits on the box corner, roughly three pixels outside the diamond there.
        const auto px = static_cast<unsigned>(std::floor(boxX[i]));
        const auto py = static_cast<unsigned>(std::floor(boxY[i]));
        HEADLESS_EXPECT(target.Sample(px, py, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // 颜色判据：u 从 0 到 1 沿第一条边，因此红半在原点一侧，绿半在原点加 U 的一侧；
    // 取两条对边的中点朝中心收一点，红绿必须各就各位。
    // The colour criterion: u runs from 0 to 1 along the first edge, so the red half sits on the origin side and
    // the green half on the origin plus U side. Sampling the midpoints of those two opposite edges, pulled slightly
    // inwards, must find red on one and green on the other.
    const auto sampleMidpoint = [&](float x0, float y0, float x1, float y1, std::uint8_t out[4]) {
        const float midX = (x0 + x1) * 0.5f;
        const float midY = (y0 + y1) * 0.5f;
        const float inX = midX + (centreX - midX) * 0.4f;
        const float inY = midY + (centreY - midY) * 0.4f;
        return target.Sample(static_cast<unsigned>(std::floor(inX)), static_cast<unsigned>(std::floor(inY)), out);
    };
    // u = 0 的边：原点与原点加 V；这条边上 u 取 0，因此是红色一侧。
    // The u = 0 edge runs from the origin to the origin plus V, so it is the red side.
    HEADLESS_EXPECT(sampleMidpoint(originX, originY, originX + edgeVx, originY + edgeVy, pixel));
    HEADLESS_EXPECT(pixel[2] > 200 && pixel[1] < 60);
    // u = 1 的边：原点加 U 与原点加 U 加 V；这条边上 u 取 1，因此是绿色一侧。
    // The u = 1 edge runs from the origin plus U to origin plus U plus V, so it is the green side.
    HEADLESS_EXPECT(sampleMidpoint(originX + edgeUx, originY + edgeUy, originX + edgeUx + edgeVx,
                                   originY + edgeUy + edgeVy, pixel));
    HEADLESS_EXPECT(pixel[1] > 200 && pixel[2] < 60);
    // 第二条边方向（v）上颜色必须不变：沿 v 走一段仍是同一种颜色，说明斜坡确实在 u 上。
    // The colour must not change along the second edge: stepping along v keeps the same colour, proving the ramp
    // really runs on u.
    HEADLESS_EXPECT(sampleMidpoint(originX + edgeUx * 0.25f, originY + edgeUy * 0.25f,
                                   originX + edgeUx * 0.25f + edgeVx, originY + edgeUy * 0.25f + edgeVy, pixel));
    HEADLESS_EXPECT(pixel[2] > 200 && pixel[1] < 60);
    std::printf("[PASS] HeadlessRenderRotatedBitmapKind\n");
    return 0;
}

int TestTextKind() {
    // kind 4 字形：四边形与图集块 1:1 对齐，因此逐像素 alpha 必须等于字形蒙版的覆盖率。
    // kind 4 glyph: the quad maps one to one onto the atlas block, so every pixel's alpha must equal the glyph
    // mask coverage.
    auto font = cmm::test::OpenLatinFont();
    if (!font) {
        std::printf("[SKIP] HeadlessRenderTextKind: no system font available\n");
        return 0;
    }
    FontStack fonts;
    fonts.Add(font);
    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(font.get());
    batch.SetFonts(&fonts);
    CrimsonDrawCommand command{};
    command.kind = CRIMSON_DRAW_TEXT_UTF8;
    command.utf8 = "H";
    command.left = 8.0f;
    command.top = 8.0f;
    command.right = 56.0f;
    command.bottom = 40.0f;
    CrimsonDrawTextParams params{};
    params.struct_size = sizeof(params);
    command.text_style = &params;
    HEADLESS_EXPECT(batch.Append(&command, 1));

    // 排版与栅格化使用与批次相同的字号，蒙版因此逐字节可比。
    // Shape and rasterize with the same pixel size the batch uses, so the mask is byte comparable.
    constexpr float kFontSize = 18.0f;
    std::vector<cmm::rendering::PositionedGlyph> glyphs;
    HEADLESS_EXPECT(font->ShapeLine("H", kFontSize, glyphs));
    HEADLESS_EXPECT(!glyphs.empty());
    cmm::rendering::GlyphMask mask;
    HEADLESS_EXPECT(font->Rasterize(glyphs[0].index, kFontSize, mask));
    HEADLESS_EXPECT(mask.width > 0 && mask.height > 0);

    const GpuDrawBatch::Instance* glyphInstance = nullptr;
    for (const auto& instance : batch.Instances())
        if (instance.params[0] == 4.0f) {
            glyphInstance = &instance;
            break;
        }
    HEADLESS_EXPECT(glyphInstance != nullptr);
    // 文字命令与宿主排版使用相同的自然基线，蒙版原点按设备像素对齐。
    // The text command uses the host layout's natural baseline and snaps the glyph mask to device pixels.
    cmm::rendering::TextLayout layout;
    HEADLESS_EXPECT(layout.Build(fonts, L"H", {}, 48.f, 32.f));
    const auto& line = layout.Lines().front();
    const auto& placed = line.glyphs.front();
    const float expectedLeft = std::floor(8.f + line.x + placed.x + float(mask.left) + 0.5f);
    const float expectedTop = std::floor(8.f + line.top + line.baseline + placed.y - float(mask.top) + 0.5f);
    HEADLESS_EXPECT(std::fabs(glyphInstance->bounds[0] - expectedLeft) <= 0.01f);
    HEADLESS_EXPECT(std::fabs(glyphInstance->bounds[1] - expectedTop) <= 0.01f);
    HEADLESS_EXPECT(std::fabs((glyphInstance->bounds[2] - glyphInstance->bounds[0]) - float(mask.width)) <= 0.01f);
    HEADLESS_EXPECT(std::fabs((glyphInstance->bounds[3] - glyphInstance->bounds[1]) - float(mask.height)) <= 0.01f);

    HEADLESS_EXPECT(target.Draw(batch));
    // 蒙版中不透明的笔画位置在缓冲里必须同样不透明；空蒙版位置必须完全为空。
    // An opaque stroke in the mask must be opaque in the buffer, and an empty mask texel must stay empty.
    unsigned opaque = 0, empty = 0, matched = 0;
    for (unsigned y = 0; y < mask.height; ++y) {
        for (unsigned x = 0; x < mask.width; ++x) {
            const auto coverage = mask.coverage[static_cast<std::size_t>(y) * mask.width + x];
            // 蒙版纹素 x 对应的像素序号是 floor(四边形左边 + x)：整数位置时像素中心正好压在纹素中心上。
            // The pixel that owns mask texel x is floor(quad left + x): for an integer position the pixel centre
            // lands exactly on the texel centre.
            const auto px = static_cast<unsigned>(std::floor(expectedLeft + float(x)));
            const auto py = static_cast<unsigned>(std::floor(expectedTop + float(y)));
            std::uint8_t pixel[4]{};
            if (!target.Sample(px, py, pixel)) continue;
            // 预乘输出在白色着色下四个通道都等于覆盖率。
            // Under a white tint all four channels of the premultiplied output equal the coverage.
            if (ChannelNear(pixel[3], coverage, 2) && ChannelNear(pixel[0], coverage, 2) &&
                ChannelNear(pixel[1], coverage, 2) && ChannelNear(pixel[2], coverage, 2)) ++matched;
            if (coverage == 255 && pixel[3] == 255) ++opaque;
            if (coverage == 0 && pixel[3] == 0) ++empty;
        }
    }
    HEADLESS_EXPECT(opaque > 0);
    HEADLESS_EXPECT(empty > 0);
    // 除少数亚像素记账差异外，绝大多数蒙版像素必须逐一相符。
    // Apart from a few sub-texel bookkeeping differences, the overwhelming majority of mask pixels must match.
    HEADLESS_EXPECT(matched * 20 >= mask.width * mask.height * 19);
    batch.Begin(font.get());
    batch.SetFonts(&fonts);
    batch.SetTransform(cmm::rendering::Matrix::Translation(40.f, 0.f));
    HEADLESS_EXPECT(batch.Append(&command, 1));
    HEADLESS_EXPECT(!batch.Instances().empty());
    HEADLESS_EXPECT(batch.Instances().front().clip[0] == 48.f);
    HEADLESS_EXPECT(batch.Instances().front().bounds[0] == expectedLeft + 40.f);

    batch.Begin(font.get());
    batch.SetFonts(&fonts);
    auto scale = cmm::rendering::Matrix::Identity();
    scale.m11 = scale.m22 = 2.f;
    batch.SetTransform(scale);
    HEADLESS_EXPECT(batch.Append(&command, 1));
    cmm::rendering::GlyphMask scaled;
    HEADLESS_EXPECT(font->Rasterize(glyphs[0].index, kFontSize * 2.f, scaled));
    HEADLESS_EXPECT(!batch.Instances().empty());
    const auto& scaledGlyph = batch.Instances().front();
    HEADLESS_EXPECT(scaledGlyph.clip[0] == 16.f);
    HEADLESS_EXPECT(scaledGlyph.bounds[2] - scaledGlyph.bounds[0] == float(scaled.width));
    std::printf("[PASS] HeadlessRenderTextKind (%u of %u mask pixels matched)\n", matched,
                mask.width * mask.height);
    return 0;
}

int TestTriangleKind() {
    // kind 7 三角形：斜边压在半像素处，覆盖率按解析边缘给出四分之三。
    // kind 7 triangle: the hypotenuse sits a half pixel away, so the analytic edge yields three quarters coverage.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Triangle(Point{0.0f, 0.0f}, Point{20.75f, 0.0f}, Point{20.75f, 64.0f},
                                      Rgba(255, 255, 255, 255), nullptr));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        // 中心离右边缘 0.25 像素：覆盖率为 0.5 + 0.25。
        // The centre is 0.25 pixels from the right edge, so coverage is 0.5 + 0.25.
        HEADLESS_EXPECT(target.Sample(20, 32, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[3], 191) && ChannelNear(pixel[0], 191));
        // 斜边在 y = 32.5 处走到 x = 10.54，因此 (15,32) 离两条边都超过一个像素，覆盖率必须是满的。
        // The hypotenuse reaches x = 10.54 at y = 32.5, so (15,32) is more than a pixel away from both edges and
        // the coverage must be full.
        HEADLESS_EXPECT(target.Sample(15, 32, pixel));
        HEADLESS_EXPECT(pixel[3] == 255);
        // 像素中心落在三角形之外时着色器根本不会执行：抗锯齿只有内侧半个像素宽。
        // A pixel centre outside the triangle never runs the shader at all: the antialiasing is only half a pixel
        // wide on the inside.
        HEADLESS_EXPECT(target.Sample(21, 32, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
        HEADLESS_EXPECT(target.Sample(10, 63, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // 零面积三角形被批次直接丢弃：不产生实例，也不写像素。
    // A zero-area triangle is dropped by the batch: no instance and no pixel.
    {
        HeadlessTarget target;
        target.Resize(64, 64);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        HEADLESS_EXPECT(batch.Triangle(Point{0.0f, 0.0f}, Point{10.0f, 0.0f}, Point{20.0f, 0.0f},
                                      Rgba(255, 255, 255, 255), nullptr));
        HEADLESS_EXPECT(batch.Instances().empty());
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        HEADLESS_EXPECT(target.Sample(5, 0, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // 半透明路径填充检查内部三角形的共享边只混合一次。
    // The translucent path fill verifies that tessellated internal edges blend only once.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        const Point square[4]{{10.0f, 10.0f}, {50.0f, 10.0f}, {50.0f, 50.0f}, {10.0f, 50.0f}};
        HEADLESS_EXPECT(batch.FillPath(square, 4, Rgba(0, 255, 0, 128), nullptr));
        HEADLESS_EXPECT(!batch.Instances().empty());
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        // 目标中心正落在两个三角形共享的对角线上：只归属其中一个，alpha 保持 128。
        // The target centre lies exactly on the diagonal the two triangles share: it belongs to one of them, so
        // alpha stays 128.
        HEADLESS_EXPECT(target.Sample(30, 30, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[3], 128) && ChannelNear(pixel[1], 128));
        HEADLESS_EXPECT(target.Sample(20, 40, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[3], 128));
        HEADLESS_EXPECT(target.Sample(5, 5, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
        HEADLESS_EXPECT(target.Sample(55, 30, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }

    // 凹多边形：L 形填充覆盖两条臂，缺口保持为空。
    // A concave polygon: the L shape fills both arms while the notch stays empty.
    {
        HeadlessTarget target;
        target.Resize(kSize, kSize);
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        const Point lShape[6]{{8.0f, 8.0f}, {40.0f, 8.0f}, {40.0f, 24.0f}, {24.0f, 24.0f}, {24.0f, 56.0f},
                              {8.0f, 56.0f}};
        HEADLESS_EXPECT(batch.FillPath(lShape, 6, Rgba(255, 0, 0, 255), nullptr));
        HEADLESS_EXPECT(target.Draw(batch));
        std::uint8_t pixel[4]{};
        // 上臂远离内部对角线，覆盖率必须是满的。
        // The top arm is far from any internal diagonal, so the coverage must be full.
        HEADLESS_EXPECT(target.Sample(30, 15, pixel));
        HEADLESS_EXPECT(pixel[3] == 255);
        // 左臂覆盖内部细分边，保持不透明。
        // The left arm stays opaque across internal tessellation edges.
        HEADLESS_EXPECT(target.Sample(15, 40, pixel));
        HEADLESS_EXPECT(pixel[3] == 255);
        // 缺口必须保持为空。
        // The notch must stay empty.
        HEADLESS_EXPECT(target.Sample(35, 40, pixel));
        HEADLESS_EXPECT(pixel[3] == 0);
    }
    std::printf("[PASS] HeadlessRenderTriangleKind\n");
    return 0;
}

int TestTexturedVertexColorMesh() {
    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    const std::uint8_t texture[16] = {255,255,255,255, 255,255,255,255,
                                      255,255,255,255, 255,255,255,255};
    const CrimsonDrawMeshVertex vertices[3] = {
        {4.0f, 4.0f, Rgba(255,0,0,255), 0.0f, 0.0f},
        {60.0f, 4.0f, Rgba(0,255,0,255), 1.0f, 0.0f},
        {4.0f, 60.0f, Rgba(0,0,255,255), 0.0f, 1.0f}};
    const std::uint32_t indices[3] = {0,1,2};
    CrimsonDrawCommand command{};
    command.kind = CRIMSON_DRAW_MESH;
    command.pixels = texture;
    command.pixel_width = 2;
    command.pixel_height = 2;
    command.stride = 8;
    command.byte_count = sizeof(texture);
    command.mesh_vertices = vertices;
    command.mesh_vertex_count = 3;
    command.mesh_indices = indices;
    command.mesh_index_count = 3;
    HEADLESS_EXPECT(batch.Append(&command, 1));
    HEADLESS_EXPECT(batch.Instances().size() == 1);
    HEADLESS_EXPECT(batch.Instances()[0].params[0] == 8.0f);
    HEADLESS_EXPECT(target.Draw(batch));
    std::uint8_t pixel[4]{};
    HEADLESS_EXPECT(target.Sample(20, 20, pixel));
    HEADLESS_EXPECT(pixel[0] > 40 && pixel[1] > 40 && pixel[2] > 40 && pixel[3] > 240);
    return 0;
}

// 图层测试的公共底纹：整张目标铺一块不透明中灰，作为“区域外必须保持原样”的参照。
// The shared backdrop of the layer tests: one opaque mid grey over the whole target, the reference for "a pixel
// outside the region must keep its value".
constexpr std::uint8_t kBackdrop = 128;

void AddBackdrop(GpuDrawBatch& batch) {
    batch.Shape(Rect{0.0f, 0.0f, 64.0f, 64.0f}, Rgba(kBackdrop, kBackdrop, kBackdrop, 255), 0.0f, 0.0f, 0.0f,
                nullptr);
}

// 层内容：面板内左右各半的黑白台阶，台阶正好落在 x = 32。
// Layer content: a black and white step inside the panel, with the step landing exactly on x = 32.
void AddPanelStep(GpuDrawBatch& batch) {
    batch.Shape(Rect{16.0f, 16.0f, 32.0f, 48.0f}, Rgba(0, 0, 0, 255), 0.0f, 0.0f, 0.0f, nullptr);
    batch.Shape(Rect{32.0f, 16.0f, 48.0f, 48.0f}, Rgba(255, 255, 255, 255), 0.0f, 0.0f, 0.0f, nullptr);
}

int TestLayerBlurOverPattern() {
    // 模糊面板压在已知底纹上：面板内的像素必须变成台阶的模糊结果，面板外足够远处必须保持底纹。
    // A blurred panel over a known pattern: pixels inside the panel must become the blurred step while pixels far
    // outside the panel must keep the backdrop.
    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    AddBackdrop(batch);                       // 实例 0
    AddPanelStep(batch);                      // 实例 1 与 2
    LayerSpec layer;
    layer.first = 1;
    layer.count = 2;
    layer.bounds = Rect{16.0f, 16.0f, 48.0f, 48.0f};
    layer.filters[0].kind = LayerFilter::Kind::Blur;
    layer.filters[0].radius = 12.0f;          // sigma = 6，3 sigma = 18 像素
    // sigma = 6, so 3 sigma is 18 pixels
    layer.filterCount = 1;
    HEADLESS_EXPECT(target.Draw(batch, {layer}, nullptr));
    HEADLESS_EXPECT(target.SkippedInstances() == 0);
    HEADLESS_EXPECT(target.RejectedLayers() == 0);

    std::uint8_t pixel[4]{};
    // 核对称，因此关于台阶镜像的两个像素之和必须回到黑加白，这一条不依赖单个采样点就能钉住核宽。
    // The kernel is symmetric, so the two pixels mirrored about the step must sum back to black plus white; this
    // pins the kernel width without leaning on any single sample.
    HEADLESS_EXPECT(target.Sample(31, 32, pixel));
    const std::uint8_t leftOfStep = pixel[0];
    HEADLESS_EXPECT(target.Sample(32, 32, pixel));
    HEADLESS_EXPECT(std::abs(int(leftOfStep) + int(pixel[0]) - 255) <= 2);
    // 当前实现记录的剖面值：模糊把台阶拉成已知斜坡，重构后必须逐点复现。
    // The profile values recorded from the current implementation: the blur spreads the step into a known ramp
    // that a refactor has to reproduce point by point.
    const struct {
        unsigned x;
        std::uint8_t value;
    } profile[]{{29, 88}, {31, 119}, {32, 135}, {34, 167}};
    for (const auto& point : profile) {
        HEADLESS_EXPECT(target.Sample(point.x, 32, pixel));
        HEADLESS_EXPECT(ChannelNear(pixel[0], point.value, 2) && ChannelNear(pixel[1], point.value, 2) &&
                        ChannelNear(pixel[2], point.value, 2) && pixel[3] == 255);
    }
    // 面板内靠左处仍接近黑色，说明模糊没有越出面板把底纹拉进来。
    // Near the panel's left edge the pixel is still nearly black, so the blur never pulled the backdrop in.
    HEADLESS_EXPECT(target.Sample(18, 32, pixel));
    HEADLESS_EXPECT(pixel[0] < 60 && pixel[1] < 60 && pixel[2] < 60);
    // 面板右侧仍接近白色，说明内容确实参与了模糊，而不是整块被清掉。
    // The panel's right side stays close to white, so the content did take part in the blur instead of being
    // wiped.
    HEADLESS_EXPECT(target.Sample(46, 32, pixel));
    HEADLESS_EXPECT(pixel[0] > 180);
    // 区域外远角必须与底纹逐通道相同：模糊只在暂存区域内发生。
    // A far corner outside the region must equal the backdrop channel by channel: the blur only happens inside
    // the scratch region.
    HEADLESS_EXPECT(target.Sample(1, 1, pixel));
    HEADLESS_EXPECT(pixel[0] == kBackdrop && pixel[1] == kBackdrop && pixel[2] == kBackdrop && pixel[3] == 255);
    std::printf("[PASS] HeadlessRenderLayerBlurOverPattern\n");
    return 0;
}

int TestLayerBlurInsideClip() {
    // 被裁剪的行里做模糊：光晕绝不能越过裁剪边界，因此紧贴裁剪外的像素必须保持底纹原值。
    // A blur inside a clipped row: the halo must never cross the clip boundary, so the pixel immediately outside
    // the clip must keep the exact backdrop value.
    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    AddBackdrop(batch);                       // 实例 0
    AddPanelStep(batch);                      // 实例 1 与 2
    LayerSpec layer;
    layer.first = 1;
    layer.count = 2;
    layer.bounds = Rect{16.0f, 16.0f, 48.0f, 48.0f};
    // 裁剪把面板在 x = 34 处切断：面板本身更宽，待合成的内容只到裁剪边界。
    // The clip cuts the panel at x = 34: the panel itself is wider, and only the content up to the clip is composited.
    layer.clip = Rect{0.0f, 0.0f, 34.0f, 64.0f};
    layer.filters[0].kind = LayerFilter::Kind::Blur;
    layer.filters[0].radius = 12.0f;
    layer.filterCount = 1;
    HEADLESS_EXPECT(target.Draw(batch, {layer}, nullptr));
    HEADLESS_EXPECT(target.RejectedLayers() == 0);

    std::uint8_t pixel[4]{};
    // 裁剪内、台阶右侧仍是被模糊的亮面（记录值 119），说明裁剪没有把内容整块丢掉；
    // 同时它已经不是底纹，证明这一列确实来自层内容。
    // Inside the clip the right side of the step is still the blurred bright face (recorded 119), so clipping did
    // not drop the content, and the value differs from the backdrop, which proves the column really came from the
    // layer.
    HEADLESS_EXPECT(target.Sample(31, 32, pixel));
    HEADLESS_EXPECT(ChannelNear(pixel[0], 119, 2) && pixel[0] < kBackdrop);
    // 裁剪边界外侧的第一个像素必须完全等于底纹：模糊光晕不得越过裁剪。
    // The first pixel outside the clip must equal the backdrop exactly: the blur halo may not cross the clip.
    HEADLESS_EXPECT(target.Sample(34, 32, pixel));
    HEADLESS_EXPECT(pixel[0] == kBackdrop && pixel[1] == kBackdrop && pixel[2] == kBackdrop);
    HEADLESS_EXPECT(target.Sample(36, 32, pixel));
    HEADLESS_EXPECT(pixel[0] == kBackdrop && pixel[1] == kBackdrop && pixel[2] == kBackdrop);
    // 裁剪外更远的左边同样保持底纹，模糊没有绕过去。
    // The far left outside the region also keeps the backdrop, so the blur did not go around the clip.
    HEADLESS_EXPECT(target.Sample(1, 32, pixel));
    HEADLESS_EXPECT(pixel[0] == kBackdrop);
    std::printf("[PASS] HeadlessRenderLayerBlurInsideClip\n");
    return 0;
}

int TestLayerRejectedRendersUnfiltered() {
    // 声明了游戏画面却没有可用画面：这一层被拒绝，必须原样画在目标上，台阶因此是硬边。
    // The game frame is declared without a usable copy: the layer is rejected and must draw unfiltered onto the
    // target, which leaves the step with hard edges.
    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    AddBackdrop(batch);
    AddPanelStep(batch);
    LayerSpec layer;
    layer.first = 1;
    layer.count = 2;
    layer.bounds = Rect{16.0f, 16.0f, 48.0f, 48.0f};
    layer.includeGameFrame = true;            // 没有提供合成游戏画面，因此这一层被拒绝
    // No synthetic game frame is supplied, so this layer is rejected
    layer.filters[0].kind = LayerFilter::Kind::Blur;
    layer.filters[0].radius = 12.0f;
    layer.filterCount = 1;
    HEADLESS_EXPECT(target.Draw(batch, {layer}, nullptr));
    HEADLESS_EXPECT(target.RejectedLayers() == 1);

    std::uint8_t pixel[4]{};
    // 硬边：台阶左侧仍是纯黑，右侧仍是纯白，没有出现模糊后的中灰。
    // Hard edges: the step keeps pure black on the left and pure white on the right, with no blurred mid grey.
    HEADLESS_EXPECT(target.Sample(30, 32, pixel));
    HEADLESS_EXPECT(pixel[0] == 0 && pixel[1] == 0 && pixel[2] == 0);
    HEADLESS_EXPECT(target.Sample(33, 32, pixel));
    HEADLESS_EXPECT(pixel[0] == 255 && pixel[1] == 255 && pixel[2] == 255);
    // 台阶上方正中央也被内容覆盖，说明整层内容都画出来了而不是被丢弃。
    // The pixel above the step centre is covered by the content too, so the whole layer drew instead of vanishing.
    HEADLESS_EXPECT(target.Sample(24, 20, pixel));
    HEADLESS_EXPECT(pixel[0] == 0);
    std::printf("[PASS] HeadlessRenderLayerRejectedRendersUnfiltered\n");
    return 0;
}

int TestLayerGameFrameSource() {
    // 合成的游戏画面就是这一层的底：台阶被模糊成中灰，说明画面确实进了暂存区域。
    // The synthetic game frame is the layer's base: the step blurs into mid grey, which proves the frame really
    // reached the scratch region.
    HeadlessTarget gameFrame;
    gameFrame.Resize(kSize, kSize);
    {
        GpuDrawBatch frame;
        frame.Begin(nullptr);
        frame.Shape(Rect{0.0f, 0.0f, 32.0f, 64.0f}, Rgba(0, 0, 0, 255), 0.0f, 0.0f, 0.0f, nullptr);
        frame.Shape(Rect{32.0f, 0.0f, 64.0f, 64.0f}, Rgba(255, 255, 255, 255), 0.0f, 0.0f, 0.0f, nullptr);
        HEADLESS_EXPECT(gameFrame.Draw(frame));
    }

    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    AddBackdrop(batch);                        // 实例 0：目标是面板外的底纹
    // Instance 0: the target's backdrop outside the panel
    LayerSpec layer;
    layer.first = 1;
    layer.count = 0;                           // 这一层没有自有内容，只有游戏画面
    // This layer has no content of its own, only the game frame
    layer.bounds = Rect{16.0f, 16.0f, 48.0f, 48.0f};
    layer.includeGameFrame = true;
    layer.filters[0].kind = LayerFilter::Kind::Blur;
    layer.filters[0].radius = 12.0f;
    layer.filterCount = 1;
    HEADLESS_EXPECT(target.Draw(batch, {layer}, &gameFrame));
    HEADLESS_EXPECT(target.RejectedLayers() == 0);

    std::uint8_t pixel[4]{};
    // 面板中心：游戏画面的台阶被模糊成记录值 136，说明合成画面确实进了暂存区域并按夹取规则取样。
    // The panel centre: the game frame's step blurs to the recorded 136, so the synthetic frame really reached
    // the scratch region and was sampled with the clamping rule.
    HEADLESS_EXPECT(target.Sample(32, 32, pixel));
    HEADLESS_EXPECT(ChannelNear(pixel[0], 136, 2) && ChannelNear(pixel[1], 136, 2));
    // 与它关于台阶镜像的像素之和回到 255：画面的台阶落在 x = 32 上，核对称就该有这条恒等式。
    // Its mirror about the step sums back to 255: the frame's step sits on x = 32, and a symmetric kernel owes
    // this identity.
    std::uint8_t mirrored[4]{};
    HEADLESS_EXPECT(target.Sample(31, 32, mirrored));
    HEADLESS_EXPECT(std::abs(int(mirrored[0]) + int(pixel[0]) - 255) <= 2);
    // 面板内靠左处仍是画面里的黑色，说明采样用的就是画面而不是底纹。
    // Near the panel's left edge the pixel is still the frame's black, so the source really is the frame.
    HEADLESS_EXPECT(target.Sample(19, 32, pixel));
    HEADLESS_EXPECT(pixel[0] < 20);
    // 面板之外画面一行都不该出现：底纹必须原封不动。
    // Not one row of the frame may appear outside the panel: the backdrop must stay untouched.
    HEADLESS_EXPECT(target.Sample(4, 4, pixel));
    HEADLESS_EXPECT(pixel[0] == kBackdrop && pixel[1] == kBackdrop && pixel[2] == kBackdrop);

    // 回退路径：同一个层在没有合成画面时必须被拒绝，且不会把画面之外的内容画出来。
    // The fallback path: the same layer must be rejected without a synthetic frame and must not draw anything
    // beyond its own content.
    HeadlessTarget fallback;
    fallback.Resize(kSize, kSize);
    GpuDrawBatch again;
    again.Begin(nullptr);
    AddBackdrop(again);
    HEADLESS_EXPECT(fallback.Draw(again, {layer}, nullptr));
    HEADLESS_EXPECT(fallback.RejectedLayers() == 1);
    HEADLESS_EXPECT(fallback.Sample(32, 32, pixel));
    HEADLESS_EXPECT(pixel[0] == kBackdrop && pixel[1] == kBackdrop && pixel[2] == kBackdrop);
    std::printf("[PASS] HeadlessRenderLayerGameFrameSource\n");
    return 0;
}

int TestLayerShadowPass() {
    // 投影：面板外紧邻区域的底纹必须被投影压暗，而离得更远处不受影响。
    // The shadow pass: the backdrop right next to the panel must darken under the shadow while a further pixel
    // stays untouched.
    HeadlessTarget target;
    target.Resize(kSize, kSize);
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    AddBackdrop(batch);
    batch.Shape(Rect{20.0f, 20.0f, 44.0f, 44.0f}, Rgba(255, 255, 255, 255), 0.0f, 0.0f, 0.0f, nullptr);
    LayerSpec layer;
    layer.first = 1;
    layer.count = 1;
    layer.bounds = Rect{20.0f, 20.0f, 44.0f, 44.0f};
    layer.filters[0].kind = LayerFilter::Kind::Shadow;
    layer.filters[0].radius = 8.0f;
    layer.filters[0].offset[0] = 6.0f;
    layer.filters[0].offset[1] = 6.0f;
    layer.filters[0].color[0] = 0.0f;
    layer.filters[0].color[1] = 0.0f;
    layer.filters[0].color[2] = 0.0f;
    layer.filters[0].color[3] = 1.0f;
    layer.filterCount = 1;
    HEADLESS_EXPECT(target.Draw(batch, {layer}, nullptr));
    std::uint8_t pixel[4]{};
    // 面板内部保持纯白：投影只垫在内容之下。
    // The panel interior stays pure white: the shadow only sits under the content.
    HEADLESS_EXPECT(target.Sample(32, 32, pixel));
    HEADLESS_EXPECT(pixel[0] == 255 && pixel[1] == 255 && pixel[2] == 255);
    // 右下方向的投影落在底纹上，明显压暗。
    // The shadow falls towards the lower right onto the backdrop and visibly darkens it.
    HEADLESS_EXPECT(target.Sample(48, 48, pixel));
    HEADLESS_EXPECT(pixel[0] < kBackdrop - 20);
    // 反方向没有投影：左上角保持底纹。
    // There is no shadow in the opposite direction: the top left keeps the backdrop.
    HEADLESS_EXPECT(target.Sample(10, 10, pixel));
    HEADLESS_EXPECT(pixel[0] == kBackdrop);
    std::printf("[PASS] HeadlessRenderLayerShadowPass\n");
    return 0;
}

// 参考页面的模组标识：测试与命令行导出共用同一页，探针像素才有意义。
// The reference page's mod identity: the test and the command-line dump share the page, which is what makes the
// probe pixels meaningful.
constexpr const char* kReferenceModId = "headless_reference";

int ReferenceTabs(const char*, CrimsonModTabList* out, void*) {
    static CrimsonModTabDescriptor tabs[2]{{"general", "General"}, {"visuals", "Visuals"}};
    *out = {tabs, 2};
    return 1;
}

int ReferenceTabContent(const char*, const char* tab_key, CrimsonModTabContent* out, void*) {
    static const char* options[3]{"Low", "Balanced", "High"};
    static CrimsonModSettingItem general[6]{};
    static CrimsonModSettingItem visuals[3]{};
    static bool initialised = false;
    if (!initialised) {
        initialised = true;
        general[0].key = "Reference.Enabled";
        general[0].title = "Enable the reference row";
        general[0].description = "Toggles a boolean value.";
        general[0].control_type = CRIMSON_CONTROL_TOGGLE;
        general[0].current_value.type = CRIMSON_VALUE_BOOL;
        general[0].current_value.bool_val = 1;

        general[1].key = "Reference.Scale";
        general[1].title = "Scale factor";
        general[1].description = "A float slider with a numeric readout.";
        general[1].control_type = CRIMSON_CONTROL_SLIDER;
        general[1].current_value.type = CRIMSON_VALUE_FLOAT;
        general[1].current_value.float_val = 0.6f;
        general[1].constraints.min_value = 0.0f;
        general[1].constraints.max_value = 1.0f;
        general[1].constraints.step = 0.05f;
        general[1].constraints.value_format = "%.2f";

        general[2].key = "Reference.Quality";
        general[2].title = "Quality preset";
        general[2].description = "A three entry dropdown.";
        general[2].control_type = CRIMSON_CONTROL_DROPDOWN;
        general[2].current_value.type = CRIMSON_VALUE_INT;
        general[2].current_value.int_val = 1;
        general[2].constraints.options = options;
        general[2].constraints.option_count = 3;

        general[3].key = "Reference.Apply";
        general[3].title = "Apply the reference change";
        general[3].description = "A plain button row.";
        general[3].control_type = CRIMSON_CONTROL_BUTTON;
        general[3].constraints.button_text = "Apply";

        general[4].key = "Reference.Note";
        general[4].title = "Reference note";
        general[4].description = "A long body row that the page wraps into paragraphs.";
        general[4].control_type = CRIMSON_CONTROL_LONG_TEXT;

        general[5].key = "Reference.Tint";
        general[5].title = "Tint colour";
        general[5].description = "A colour value with channel rows.";
        general[5].control_type = CRIMSON_CONTROL_COLOR;
        general[5].current_value.type = CRIMSON_VALUE_COLOR;
        general[5].current_value.color_val = CrimsonColorRGBA{200, 140, 90, 255};

        visuals[0].key = "Reference.Brightness";
        visuals[0].title = "Brightness";
        visuals[0].description = "A second slider on the visuals tab.";
        visuals[0].control_type = CRIMSON_CONTROL_SLIDER;
        visuals[0].current_value.type = CRIMSON_VALUE_FLOAT;
        visuals[0].current_value.float_val = 0.35f;
        visuals[0].constraints.min_value = 0.0f;
        visuals[0].constraints.max_value = 1.0f;
        visuals[0].constraints.step = 0.05f;
        visuals[0].constraints.value_format = "%.2f";

        visuals[1].key = "Reference.Contrast";
        visuals[1].title = "Contrast";
        visuals[1].description = "A second slider on the visuals tab.";
        visuals[1].control_type = CRIMSON_CONTROL_SLIDER;
        visuals[1].current_value.type = CRIMSON_VALUE_FLOAT;
        visuals[1].current_value.float_val = 0.5f;
        visuals[1].constraints.min_value = 0.0f;
        visuals[1].constraints.max_value = 1.0f;
        visuals[1].constraints.step = 0.05f;
        visuals[1].constraints.value_format = "%.2f";

        visuals[2].key = "Reference.Overlay";
        visuals[2].title = "Enable the overlay";
        visuals[2].description = "A boolean on the visuals tab.";
        visuals[2].control_type = CRIMSON_CONTROL_TOGGLE;
        visuals[2].current_value.type = CRIMSON_VALUE_BOOL;
        visuals[2].current_value.bool_val = 0;

    }
    static CrimsonModSection generalSections[2]{{"reference", "Reference controls", general, 4},
                                                {"reference_more", "Reference details", general + 4, 2}};
    static CrimsonModSection visualSections[1]{{"visuals", "Visual adjustments", visuals, 3}};
    const bool generalTab = tab_key && std::strcmp(tab_key, "visuals") != 0;
    *out = generalTab ? CrimsonModTabContent{generalSections, 2} : CrimsonModTabContent{visualSections, 1};
    return 1;
}

// 等待后台字体就绪；生产帧只查询就绪状态，测试必须等它完成才能断言文字与材质像素。
// Wait for the background fonts; production frames only poll readiness while a test needs them finished before
// it can assert text and material pixels.
bool WaitForFonts() {
    auto& fonts = cmm::FontLoader::Instance();
    const auto start = GetTickCount64();
    while (!fonts.IsReady()) {
        if (GetTickCount64() - start > 15000) return false;
        Sleep(1);
    }
    return true;
}

// 页面选择：与命令行参数共用，避免测试与人工导出的页面不一致。
// The page selector, shared with the command line so a manual dump and the test always show the same page.
enum class Page { List, Settings, Visuals };

bool ParsePage(const std::string& name, Page& page) {
    if (name == "list") page = Page::List;
    else if (name == "settings") page = Page::Settings;
    else if (name == "visuals") page = Page::Visuals;
    else return false;
    return true;
}

// 渲染一个页面并返回记录好的批次；调用方负责绘制目标与批次的存活期。
// Render one page and return the recorded batch; the caller owns the drawing target and the batch lifetime.
bool RenderPage(Page page, unsigned width, unsigned height, const std::string& language, GfxRecord& record) {
    using namespace cmm;
    // 字体加载是幂等的：已经初始化时直接返回，因此命令行导出可以独立跑一次。
    // Font loading is idempotent and returns at once when already initialised, so a command-line dump can run on
    // its own.
    FontLoader::Instance().Initialize(GetModuleHandleW(nullptr));
    if (!WaitForFonts()) return false;
    auto& registry = ModRegistry::Instance();
    registry.Clear();
    CrimsonModRegistration registration{};
    registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    registration.struct_size = sizeof(registration);
    registration.mod_id = kReferenceModId;
    registration.fallback_name = "Reference page";
    registration.get_tabs = ReferenceTabs;
    registration.get_tab_content = ReferenceTabContent;
    if (!registry.RegisterMod(&registration)) return false;

    auto& renderer = OverlayRenderer::Instance();
    if (!renderer.Initialize(GetModuleHandleW(nullptr))) return false;
    I18nManager::Instance().SetActiveLanguage(language);
    record.Attach(width, height);
    auto& surface = record.surface;
    auto& input = OverlayInput::Instance();
    renderer.NotifyOpened();
    renderer.ReturnToModList();
    input.Reset();

    const auto render = [&](int frames, unsigned sleepMs) {
        for (int i = 0; i < frames; ++i) {
            record.Begin();
            // 组织层在每帧记录前清成透明，与生产路径一致。
            // The compositor clears to transparent before recording a frame, as production does.
            surface.Clear({0.0f, 0.0f, 0.0f, 0.0f});
            if (!renderer.RenderFrame(&surface, cmm::ui::ComputeViewportMetrics(static_cast<float>(width), static_cast<float>(height)), language))
                return false;
            if (!record.batch.AcceptedAll()) return false;
            if (sleepMs) Sleep(sleepMs);
        }
        return true;
    };

    // 列表页先跑几帧，让页签与行快照建立起来。
    // A few list-page frames let the tab and row snapshots build up.
    if (!render(3, 8)) return false;
    if (page != Page::List) {
        // 详情页状态直接置位而不按键：命令行走同一段代码，导出的页面因此可重复。
        // The detail page is set directly instead of through key presses, so the same code path serves the command
        // line and the dump stays repeatable.
        registry.EnsureModTabsLoaded(0, language);
        const std::size_t tab = page == Page::Visuals ? 1u : 0u;
        registry.EnsureTabContentLoaded(0, tab, language);
        auto& model = renderer.Controller().TestModel();
        model.inDetail = true;
        model.radialSelection = false;
        model.hostControlsPage = false;
        model.activeModIndex = 0;
        model.activeModId = kReferenceModId;
        model.activeTabIndex = tab;
        model.selectedRowIndex = 0;
        model.scrollOffset = 0.0f;
        model.targetScrollOffset = 0.0f;
        model.fadeProgress = 1.0f;
    }
    // 让淡入、焦点与页签动画走到终态；时间驱动的动画在约 0.6 秒后完全静止。
    // Let the fade, focus and tab animations reach their end state; time driven animations settle after about
    // 0.6 seconds.
    return render(40, 16);
}

// 把菜单页面导出成 PNG；测试与命令行都调用它。
// Dump a menu page to a PNG; both the test and the command line call this.
bool DumpPage(Page page, unsigned width, unsigned height, const std::string& language,
              const std::string& path) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        // 重复初始化返回 RPC_E_CHANGED_MODE，此时 COM 已可用。
        // A repeated initialisation returns RPC_E_CHANGED_MODE, in which case COM is already usable.
    }
    struct ComScope {
        ~ComScope() { CoUninitialize(); }
    } comScope;
    GfxRecord record;
    if (!RenderPage(page, width, height, language, record)) {
        std::fprintf(stderr, "Headless dump: rendering the page failed\n");
        return false;
    }
    HeadlessTarget target;
    target.Resize(width, height);
    target.Clear(0, 0, 0, 0);
    if (!target.Draw(record.batch)) {
        std::fprintf(stderr, "Headless dump: rasterizing the batch failed\n");
        return false;
    }
    const bool written = cmm::test::WritePng(path.c_str(), target.Pixels().data(), width, height);
    std::printf("Headless dump: page %ux%u with %zu instances written to %s: %s\n", width, height,
                record.batch.Instances().size(), path.c_str(), written ? "ok" : "failed");
    // 图片已经落盘，菜单资源可以立刻释放。
    // The image is on disk, so the menu resources can go away right away.
    cmm::OverlayRenderer::Instance().Release();
    cmm::OverlayAssets::Instance().ReleaseResources();
    return written;
}

} // namespace

// 公开给测试入口：逐种实例类型的像素断言。
// Exposed to the test entry point: the pixel assertions for every instance kind.
int TestHeadlessRenderPrimitives() { return TestPrimitiveKinds(); }
int TestHeadlessRenderAtlasKinds() {
    if (TestAtlasGradientAndUiBitmapKinds() != 0) return 1;
    if (TestRotatedBitmapKind() != 0) return 1;
    constexpr unsigned kW = 16;
    constexpr unsigned kH = 16;
    std::vector<std::uint8_t> red(kW * kH * 4, 0);
    std::vector<std::uint8_t> green(kW * kH * 4, 0);
    for (size_t i = 0; i < kW * kH; ++i) {
        red[i * 4 + 2] = 255;
        red[i * 4 + 3] = 255;
        green[i * 4 + 1] = 255;
        green[i * 4 + 3] = 255;
    }
    GpuDrawBatch batch;
    batch.Begin(nullptr);
    HEADLESS_EXPECT(batch.AddUiBitmap(0x1234ull, red.data(), kW, kH, kW * 4, 1));
    HEADLESS_EXPECT(batch.UiAtlasSlices() == 1);
    HEADLESS_EXPECT(batch.UiFullUploadPending());
    HEADLESS_EXPECT(batch.UiDirtyRects().size() == 1);
    HEADLESS_EXPECT(batch.UiDemandBytes() == kW * kH * 4);
    const std::uint64_t rev1 = batch.UiUploadRevision();
    batch.Begin(nullptr);
    HEADLESS_EXPECT(batch.UiDirtyRects().empty());
    HEADLESS_EXPECT(!batch.UiFullUploadPending());
    HEADLESS_EXPECT(batch.UiPrevUploadRevision() == rev1);
    HEADLESS_EXPECT(batch.AddUiBitmap(0x1234ull, green.data(), kW, kH, kW * 4, 2));
    HEADLESS_EXPECT(batch.UiAtlasSlices() == 1);
    HEADLESS_EXPECT(!batch.UiFullUploadPending());
    HEADLESS_EXPECT(batch.UiDemandBytes() == kW * kH * 4);
    HEADLESS_EXPECT(batch.UiUploadRevision() != rev1);
    HEADLESS_EXPECT(batch.UiDirtyRects().size() == 1);
    const auto dirty = batch.UiDirtyRects().front();
    HEADLESS_EXPECT(dirty.slice == 0 && dirty.width == kW && dirty.height == kH);
    HEADLESS_EXPECT(batch.UiQuad(0x1234ull, 0.0f, 0.0f, float(kW), float(kH),
                                 Rect{0.0f, 0.0f, float(kW), float(kH)},
                                 Rgba(255, 255, 255, 255), Rect{0.0f, 0.0f, float(kW), float(kH)}));
    HeadlessTarget target;
    target.Resize(kW, kH);
    HEADLESS_EXPECT(target.Draw(batch));
    const auto& out = target.Pixels();
    HEADLESS_EXPECT(out[0] == 0 && out[1] == 255 && out[2] == 0 && out[3] == 255);
    std::printf("[PASS] HeadlessRenderInPlaceUiAtlasUpdate\n");
    return 0;
}
int TestHeadlessRenderText() { return TestTextKind(); }
int TestHeadlessRenderTriangles() {
    if (TestTriangleKind() != 0) return 1;
    return TestTexturedVertexColorMesh();
}
// 图层解析路径：模糊、裁剪、回退与投影。
// The layer resolution path: blur, clipping, fallback and shadow.
int TestHeadlessRenderLayers() {
    if (TestLayerBlurOverPattern() != 0) return 1;
    if (TestLayerBlurInsideClip() != 0) return 1;
    if (TestLayerRejectedRendersUnfiltered() != 0) return 1;
    if (TestLayerGameFrameSource() != 0) return 1;
    if (TestLayerShadowPass() != 0) return 1;
    return 0;
}

// 整张设置页的探针回归：先渲染参考页，再核对当前实现记录下来的几个像素。
// 探针坐标从页面模型取，而不是写死数字：布局一变探针仍然指向同一个控件，材质或颜色一变就会被抓到。
// Probe regression for a whole settings page: render the reference page, then check pixels recorded from the
// current implementation. The probe coordinates come from the page model rather than hard-coded numbers, so a
// layout change keeps a probe on the same control while a material or colour change is caught.
int TestHeadlessRenderSettingsPage() {
    using namespace cmm;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        // 重复初始化返回 RPC_E_CHANGED_MODE，COM 已经可用。
        // A repeated initialisation returns RPC_E_CHANGED_MODE and COM is already available.
    }
    struct ComScope {
        ~ComScope() { CoUninitialize(); }
    } comScope;

    // 用 1920x1080 设计分辨率渲染：ComputeViewportMetrics 在这个尺寸下 scale=1、origin=0，
    // 模型里的逻辑坐标就是设备像素，探针坐标可以直接取自模型；换成别的尺寸会按 screenH/1080 缩放并居中，
    // 探针就必须先做一次视口变换。
    // Render at the 1920x1080 design resolution: ComputeViewportMetrics yields scale=1 and origin=0 there, so the
    // model's logical coordinates are device pixels and probe coordinates can be taken straight from the model. At
    // any other size the UI is scaled by screenH/1080 and centred, and every probe would need the viewport
    // transform applied first.
    constexpr unsigned kWidth = 1920;
    constexpr unsigned kHeight = 1080;
    GfxRecord record;
    HEADLESS_EXPECT(RenderPage(Page::Settings, kWidth, kHeight, "eng", record));

    HeadlessTarget target;
    target.Resize(kWidth, kHeight);
    target.Clear(0, 0, 0, 0);
    HEADLESS_EXPECT(target.Draw(record.batch));
    // 被跳过或未解析的计数必须为零，否则探针像素背后就有没复刻的着色，基准不可信。
    // The skipped and unresolved counters must be zero, otherwise a probe pixel sits on shading this rasterizer
    // does not reproduce and the baseline cannot be trusted.
    HEADLESS_EXPECT(target.SkippedInstances() == 0);

    // 可选导出：设置 CMM_HEADLESS_DUMP_DIR 即可把这一帧写到磁盘上人工看。
    // Optional dump: setting CMM_HEADLESS_DUMP_DIR writes this frame to disk for a human to look at.
    if (const auto* directory = std::getenv("CMM_HEADLESS_DUMP_DIR")) {
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        const auto path = std::filesystem::path(directory) / L"settings_page.png";
        HEADLESS_EXPECT(cmm::test::WritePng(path.string().c_str(), target.Pixels().data(), kWidth, kHeight));
        std::printf("Headless dump: settings page written to %s\n", path.string().c_str());
    }

    const auto& model = OverlayRenderer::Instance().Controller().GetModelForTests();
    // 页面必须有行，否则下面的探针无从谈起。
    // The page must have rows, otherwise the probes below have nothing to point at.
    HEADLESS_EXPECT(model.rows.size() >= 4);
    // 找到参考页里几个语义明确的控件；找不到就说明布局改了，测试应当直接失败。
    // Locate the controls with clear semantics on the reference page; a missing one means the layout changed and
    // the test must fail rather than silently probe the wrong spot.
    // 按行类型找控件，而不是按控件类型：分节标题行沿用条目的 control_type（CRIMSON_CONTROL_TOGGLE = 0），
    // 但 kind 是 RowKind::Section，既不画控件也没有命中区域，按 control_type 找会选中标题行。
    // Select rows by row kind, not by control type: a section header inherits its item's control_type
    // (CRIMSON_CONTROL_TOGGLE = 0) while its kind is RowKind::Section, so it draws no control and has no hit area,
    // and matching on control_type would pick the header instead of the control row.
    const ui::DisplayRow* toggleRow = nullptr;
    const ui::DisplayRow* sliderRow = nullptr;
    const ui::DisplayRow* buttonRow = nullptr;
    for (const auto& row : model.rows) {
        if (!toggleRow && row.kind == ui::RowKind::Toggle) toggleRow = &row;
        if (!sliderRow && row.kind == ui::RowKind::Slider) sliderRow = &row;
        if (!buttonRow && row.kind == ui::RowKind::Button) buttonRow = &row;
    }
    HEADLESS_EXPECT(toggleRow != nullptr);
    HEADLESS_EXPECT(sliderRow != nullptr);
    HEADLESS_EXPECT(buttonRow != nullptr);
    // 普通开关行没有 toggleBounds，这不是产品缺陷：该字段只属于排序项（RowKind::ReorderItem）右侧的开关区，
    // 由 cmm_ui_controller.cpp 的布局分支写入、也只在那里被绘制与命中测试。普通开关（RowKind::Toggle）
    // 用左右箭头加中间的取值文本与分页圆点绘制，命中测试同样走左右箭头，因此这里断言箭头区域非空，
    // 探针落在右箭头中心；若行被视口剔除，箭头区域同样为零，断言照样会报。
    // A plain toggle row has no toggleBounds, and that is not a product bug: the field belongs to the right-hand
    // toggle area of a reorder item (RowKind::ReorderItem), written by the layout branch in cmm_ui_controller.cpp
    // and drawn and hit-tested only there. A plain toggle (RowKind::Toggle) is drawn with its left/right arrows
    // plus the value text and pagination dots between them, and hit-tested through the same arrows, so the
    // assertion targets the arrow bounds and the probe sits on the right arrow; a row culled by the viewport
    // zeroes the arrows too, so the assertion still fires in that case.
    HEADLESS_EXPECT(toggleRow->rightArrowBounds.right > toggleRow->rightArrowBounds.left);
    HEADLESS_EXPECT(toggleRow->leftArrowBounds.right > toggleRow->leftArrowBounds.left);
    HEADLESS_EXPECT(toggleRow->bounds.bottom > toggleRow->bounds.top);
    HEADLESS_EXPECT(sliderRow->sliderTrackBounds.right > sliderRow->sliderTrackBounds.left);
    HEADLESS_EXPECT(buttonRow->inlineBtnBounds.right > buttonRow->inlineBtnBounds.left);
    // 参考页内容比视口矮，因此没有滚动条：滚动条轨道为零是预期，这里不断言它，也不拿它做探针。
    // The reference page is shorter than the viewport, so no scrollbar exists: an empty track is expected, and it
    // is neither asserted nor used as a probe.

    const auto centreY = [](const Rect& rect) { return static_cast<unsigned>((rect.top + rect.bottom) * 0.5f); };

    struct ProbeExpectation {
        const char* name;
        unsigned x;
        unsigned y;
        unsigned patchW;
        unsigned patchH;
        int tolerance;
        std::uint8_t bgra[4];
        // 被宿主缺陷盖住的探针置 true：打印实际值并指出原因，但不计入失败，修复后重新记录再改回 false。
        // True for probes covered by a host defect: the actual value is printed with the reason but not counted as a
        // failure; re-record and clear the flag once the host fix lands.
        bool blocked;
    };
    // 探针（坐标来自当前布局，颜色取自当前实现）。量规填充与空白段是噪声材质：单点 3x3 邻域最大通道差可达 4、
    // 整段标准差约 3.5，容差 2 的单点探针无法稳定成立，因此这两条改用补丁均值（12x3），其余用 8x3 补丁均值吸收
    // 材料渐变；容差按噪声幅度取值，仍能区分黑（0）、边框灰（108）与填充亮噪点（~235）。
    // Probes (coordinates from the current layout, colours recorded from the current implementation). The gauge fill
    // and empty segments are noise materials: the flattest single point still varies by 4 within 3x3 and the segment
    // standard deviation is ~3.5, so a tolerance-2 point probe cannot hold; those two use 12x3 patch means and the
    // others 8x3 patch means to absorb material gradients. Tolerances follow the noise amplitude yet still separate
    // black (0), border grey (108) and the bright fill noise (~235).
    HEADLESS_EXPECT(model.tabs.size() >= 2);
    HEADLESS_EXPECT(model.tabs[0].bounds.bottom > model.tabs[0].bounds.top);
    const ProbeExpectation probes[]{
        {"focused_row_bg", static_cast<unsigned>(toggleRow->bounds.left) + 500u,
            centreY(toggleRow->bounds) - 1u, 8u, 3u, 3, {47, 52, 55, 253}, false},
        {"slider_row_bg", static_cast<unsigned>(sliderRow->bounds.left) + 500u,
            centreY(sliderRow->bounds) - 1u, 8u, 3u, 3, {39, 41, 44, 253}, false},
        // 轨道十分为一处应在填充段，四分之三处应在空白段：合起来钉住“值 0.6 映射成 60% 填充”这条映射。
        // A tenth into the track must be on the filled segment and three quarters on the empty one; together they pin
        // the mapping from the value 0.6 to a 60% fill.
        {"slider_fill", static_cast<unsigned>(sliderRow->sliderTrackBounds.left +
                                              (sliderRow->sliderTrackBounds.right -
                                               sliderRow->sliderTrackBounds.left) * 0.10f),
            centreY(sliderRow->sliderTrackBounds) - 1u, 12u, 3u, 6, {223, 235, 237, 255}, false},
        // 空白段期望来自烘焙噪声资源 Tile_Noise_GaugeBack 而不是边框色 #6c6c6c：资源实测 256x256 均值
        // bgra≈77,76,75（最小 15..18、最大约 100、alpha 255）；#6c6c6c 是另一把边框画刷画的
        // 上下两行（y=278 与 y=282），本补丁只取 y=279..281 的内部行。绘制用的是该噪声的子矩形裁剪，局部均值
        // （约 81,81,80）与整张资源均值略有出入属正常，因此按渲染补丁均值记录；若之后读到纯黑或边框灰，
        // 说明瓦片着色/uv 又回归缺陷。
        // The empty segment expects the baked noise resource Tile_Noise_GaugeBack, not the border colour #6c6c6c:
        // the resource measures 256x256 with mean bgra ~77,76,75 (min 15..18, max ~100, alpha 255); #6c6c6c is
        // painted by a separate border brush on the top and bottom rows (y=278 and y=282), while this patch
        // covers only the interior rows y=279..281. The draw uses a sub-rect crop of the
        // noise, so its local mean (~81,81,80) legitimately differs from the whole-texture mean; the render patch
        // mean is therefore recorded. A later pure-black or border-grey reading means the tile colour/uv regressed.
        {"slider_empty", static_cast<unsigned>(sliderRow->sliderTrackBounds.left +
                                               (sliderRow->sliderTrackBounds.right -
                                                sliderRow->sliderTrackBounds.left) * 0.75f),
            centreY(sliderRow->sliderTrackBounds) - 1u, 12u, 3u, 6, {81, 81, 80, 255}, false},
        // 按钮填充取在上内边距处（左边距 +40、上边距 +6）：该补丁 8x3 内最大偏差 1.3，避开居中的文字。
        // Button fill sampled in the top padding (left +40, top +6): the 8x3 patch there deviates by at most 1.3 per
        // channel and stays clear of the centred label.
        {"apply_button", static_cast<unsigned>(buttonRow->inlineBtnBounds.left) + 40u,
            static_cast<unsigned>(buttonRow->inlineBtnBounds.top) + 6u, 8u, 3u, 3, {40, 42, 44, 254}, false},
    };
    int failures = 0;
    for (const auto& probe : probes) {
        // 补丁均值：噪声材质上单点不稳定，改用补丁内逐像素均值比较。
        // Patch mean: single points are unstable on noise materials, so compare the per-pixel mean over the patch.
        double sum[4]{0.0, 0.0, 0.0, 0.0};
        unsigned counted = 0;
        bool outside = false;
        for (unsigned dy = 0; dy < probe.patchH && !outside; ++dy) {
            for (unsigned dx = 0; dx < probe.patchW; ++dx) {
                std::uint8_t pixel[4]{};
                if (!target.Sample(probe.x + dx, probe.y + dy, pixel)) {
                    outside = true;
                    break;
                }
                for (int channel = 0; channel < 4; ++channel) sum[channel] += pixel[channel];
                ++counted;
            }
        }
        if (outside || !counted) {
            std::fprintf(stderr, "[PROBE] %s patch at %u,%u is outside the target\n", probe.name, probe.x, probe.y);
            ++failures;
            continue;
        }
        std::uint8_t mean[4];
        for (int channel = 0; channel < 4; ++channel)
            mean[channel] = static_cast<std::uint8_t>(std::lround(sum[channel] / double(counted)));
        if (probe.blocked) {
            std::printf("[BLOCKED] %s patch %ux%u at %u,%u mean bgra=%u,%u,%u,%u — covered by a host defect; "
                        "re-record after the fix\n",
                        probe.name, probe.patchW, probe.patchH, probe.x, probe.y, mean[0], mean[1], mean[2], mean[3]);
            continue;
        }
        const bool recorded = probe.bgra[0] || probe.bgra[1] || probe.bgra[2] || probe.bgra[3];
        std::printf("[PROBE] %s patch %ux%u at %u,%u mean bgra=%u,%u,%u,%u%s\n", probe.name, probe.patchW,
                    probe.patchH, probe.x, probe.y, mean[0], mean[1], mean[2], mean[3],
                    recorded ? "" : " (unrecorded)");
        if (!recorded) continue;
        bool matched = true;
        for (int channel = 0; channel < 4; ++channel)
            matched = matched && ChannelNear(mean[channel], probe.bgra[channel], probe.tolerance);
        if (!matched) {
            std::fprintf(stderr, "Probe %s patch %ux%u at %u,%u expected mean bgra=%u,%u,%u,%u (tol %d) but saw "
                         "%u,%u,%u,%u\n",
                         probe.name, probe.patchW, probe.patchH, probe.x, probe.y, probe.bgra[0], probe.bgra[1],
                         probe.bgra[2], probe.bgra[3], probe.tolerance, mean[0], mean[1], mean[2], mean[3]);
            ++failures;
        }
    }
    HEADLESS_EXPECT(failures == 0);
    // 探针读完后释放菜单资源，后续测试不会继承这次渲染的缓存。
    // Release the menu resources once the probes are read so later tests do not inherit this frame's caches.
    OverlayRenderer::Instance().Release();
    OverlayAssets::Instance().ReleaseResources();
    std::printf("[PASS] HeadlessRenderSettingsPage\n");
    return 0;
}

// 自动保存触发需要重启的 Toast 通知无头渲染回归与 PNG 导出。
// Headless render regression and PNG dump for the restart-required Toast triggered by auto-save.
int TestHeadlessRenderAutoSaveToast() {
    using namespace cmm;
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        // 重复初始化返回 RPC_E_CHANGED_MODE，COM 已经可用。
        // A repeated initialisation returns RPC_E_CHANGED_MODE and COM is already available.
    }
    struct ComScope {
        ~ComScope() { CoUninitialize(); }
    } comScope;

    constexpr unsigned kWidth = 1920;
    constexpr unsigned kHeight = 1080;
    const bool oldAutoSave = HostConfigStore::Instance().GetSnapshot().auto_save;
    const bool oldToastsEnabled = HostConfigStore::Instance().GetSnapshot().toasts_enabled;
    HostConfigStore::Instance().UpdateAutoSave(true);
    HostConfigStore::Instance().UpdateToastsEnabled(true);

    FontLoader::Instance().Initialize(GetModuleHandleW(nullptr));
    HEADLESS_EXPECT(WaitForFonts());
    auto& registry = ModRegistry::Instance();
    registry.Clear();

    struct AutoSaveToastState {
        CrimsonModSettingItem item = crimson::RequiresRestart(
            crimson::Toggle("Toast.Restart", "Need restart setting", false));
        CrimsonModSection section{"general", "General", &item, 1};
    } toastState;
    CrimsonModRegistration registration{};
    registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    registration.struct_size = sizeof(registration);
    registration.mod_id = kReferenceModId;
    registration.fallback_name = "Reference page";
    registration.user_data = &toastState;
    registration.get_tabs = ReferenceTabs;
    registration.get_tab_content = [](const char*, const char*, CrimsonModTabContent* out, void* user) -> int {
        auto& state = *static_cast<AutoSaveToastState*>(user);
        out->sections = &state.section;
        out->section_count = 1;
        return 1;
    };
    registration.on_save_config = [](const CrimsonModConfigEntry*, uint32_t, void*) {};
    HEADLESS_EXPECT(registry.RegisterMod(&registration));

    auto& renderer = OverlayRenderer::Instance();
    HEADLESS_EXPECT(renderer.Initialize(GetModuleHandleW(nullptr)));
    const std::string oldLanguage = I18nManager::Instance().GetActiveLanguage();
    const std::string language = "eng";
    I18nManager::Instance().SetActiveLanguage(language);
    GfxRecord record;
    record.Attach(kWidth, kHeight);
    auto& surface = record.surface;
    renderer.NotifyOpened();
    renderer.ReturnToModList();
    OverlayInput::Instance().Reset();

    const auto renderFrames = [&](int frames, unsigned sleepMs) {
        for (int i = 0; i < frames; ++i) {
            record.Begin();
            surface.Clear({0.0f, 0.0f, 0.0f, 0.0f});
            if (!renderer.RenderFrame(&surface, cmm::ui::ComputeViewportMetrics(static_cast<float>(kWidth), static_cast<float>(kHeight)), language))
                return false;
            if (!record.batch.AcceptedAll()) return false;
            if (sleepMs) Sleep(sleepMs);
        }
        return true;
    };

    HEADLESS_EXPECT(renderFrames(3, 8));
    registry.EnsureModTabsLoaded(0, language);
    registry.EnsureTabContentLoaded(0, 0, language);
    auto& model = renderer.Controller().TestModel();
    model.inDetail = true;
    model.radialSelection = false;
    model.hostControlsPage = false;
    model.activeModIndex = 0;
    model.activeModId = kReferenceModId;
    model.activeTabIndex = 0;
    model.selectedRowIndex = 0;
    model.scrollOffset = 0.0f;
    model.targetScrollOffset = 0.0f;
    model.fadeProgress = 1.0f;
    HEADLESS_EXPECT(renderFrames(40, 16));

    // 修改开关并按自动保存模式保存，确认不弹模态框而是产生 Toast。
    // Toggle an item and save in auto-save mode; verify no modal dialog opens and a Toast is queued.
    registry.ClearToasts();
    HEADLESS_EXPECT(registry.ApplySettingChange(
        kReferenceModId, "general", "Toast.Restart", OwnedSettingValue::FromC(crimson::Value(true))));
    HEADLESS_EXPECT(registry.SaveMod(0, nullptr, true));
    HEADLESS_EXPECT(!registry.GetActiveDialog());
    HEADLESS_EXPECT(registry.HasToastWork());

    // 首帧调用先启动 Toast 计时器，随后推进 300ms 使淡入达到完全不透明再叠加渲染。
    // Call RenderToasts once to start the toast clock, then advance 300 ms so fade-in reaches full opacity.
    const uint64_t toastStartMs = GetTickCount64();
    record.Begin();
    surface.Clear({0.0f, 0.0f, 0.0f, 0.0f});
    renderer.Controller().RenderToasts(&surface, cmm::ui::ComputeViewportMetrics(static_cast<float>(kWidth), static_cast<float>(kHeight)), language,
                                        toastStartMs);

    record.Begin();
    surface.Clear({0.0f, 0.0f, 0.0f, 0.0f});
    HEADLESS_EXPECT(renderer.RenderFrame(&surface, cmm::ui::ComputeViewportMetrics(static_cast<float>(kWidth), static_cast<float>(kHeight)), language));
    renderer.Controller().RenderToasts(&surface, cmm::ui::ComputeViewportMetrics(static_cast<float>(kWidth), static_cast<float>(kHeight)), language,
                                        toastStartMs + 300ULL);
    HEADLESS_EXPECT(record.batch.AcceptedAll());

    HeadlessTarget target;
    target.Resize(kWidth, kHeight);
    target.Clear(0, 0, 0, 0);
    HEADLESS_EXPECT(target.Draw(record.batch));
    HEADLESS_EXPECT(target.SkippedInstances() == 0);

    if (const auto* directory = std::getenv("CMM_HEADLESS_DUMP_DIR")) {
        std::error_code ec;
        std::filesystem::create_directories(directory, ec);
        const auto path = std::filesystem::path(directory) / L"autosave_restart_toast.png";
        HEADLESS_EXPECT(cmm::test::WritePng(path.string().c_str(), target.Pixels().data(), kWidth, kHeight));
        std::printf("Headless dump: autosave restart toast written to %s\n", path.string().c_str());
    }

    registry.ClearToasts();
    I18nManager::Instance().SetActiveLanguage(oldLanguage);
    HostConfigStore::Instance().UpdateAutoSave(oldAutoSave);
    HostConfigStore::Instance().UpdateToastsEnabled(oldToastsEnabled);
    renderer.Release();
    OverlayAssets::Instance().ReleaseResources();
    std::printf("[PASS] HeadlessRenderAutoSaveToast\n");
    return 0;
}

// 汇总入口：测试主程序调用一次即可覆盖全部断言。
// The aggregate entry point: one call from the test main program covers every assertion.
int TestHeadlessRender() {
    if (TestAppendRollbackKeepsPriorClip() != 0) return 1;
    if (TestEllipseClipNestingAndRollback() != 0) return 1;
    if (TestDrawListClipScopes() != 0) return 1;
    if (TestDrawListImageQuadAndRoundedImage() != 0) return 1;
    if (TestCpuSurfaceAlphaMask() != 0) return 1;
    if (TestPaintBlendAndGradientOptions() != 0) return 1;
    if (TestDrawListOwnedPaintPointers() != 0) return 1;
    if (TestHeadlessRenderPrimitives() != 0) return 1;
    if (TestHeadlessRenderAtlasKinds() != 0) return 1;
    if (TestHeadlessRenderText() != 0) return 1;
    if (TestHeadlessRenderTriangles() != 0) return 1;
    if (TestHeadlessRenderLayers() != 0) return 1;
    if (TestHeadlessRenderSettingsPage() != 0) return 1;
    if (TestHeadlessRenderAutoSaveToast() != 0) return 1;
    return 0;
}

// 命令行入口：把任意页面导出成 PNG，供人工比较改动前后。
// 语法：cmm_unit_tests.exe --dump-page <list|settings|visuals> [--size 1920x1080] [--out 文件] [--language eng]
// 未请求该模式时返回 -1，调用方据此继续跑测试套件。
// Command-line entry: dump any page to a PNG so a human can compare before and after.
// Syntax: cmm_unit_tests.exe --dump-page <list|settings|visuals> [--size 1920x1080] [--out file] [--language eng]
// Returns -1 when the mode was not requested, so the caller can continue with the test suite.
int RunHeadlessPageDump(int argc, char** argv) {
    std::string pageName;
    std::string size = "1920x1080";
    std::string out;
    std::string language = "eng";
    bool requested = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i] ? argv[i] : "";
        const auto inlineValue = [&](const char* name) -> const char* {
            const std::string prefix = std::string(name) + "=";
            if (argument.rfind(prefix, 0) == 0) return argv[i] + prefix.size();
            return nullptr;
        };
        if (const auto* value = inlineValue("--dump-page")) {
            pageName = value;
            requested = true;
        } else if (argument == "--dump-page" && i + 1 < argc) {
            pageName = argv[++i];
            requested = true;
        } else if (const auto* value = inlineValue("--size")) {
            size = value;
        } else if (argument == "--size" && i + 1 < argc) {
            size = argv[++i];
        } else if (const auto* value = inlineValue("--out")) {
            out = value;
        } else if (argument == "--out" && i + 1 < argc) {
            out = argv[++i];
        } else if (const auto* value = inlineValue("--language")) {
            language = value;
        } else if (argument == "--language" && i + 1 < argc) {
            language = argv[++i];
        }
    }
    if (!requested) return -1;

    Page page = Page::Settings;
    if (!ParsePage(pageName, page)) {
        std::fprintf(stderr, "Unknown page '%s'; use list, settings or visuals\n", pageName.c_str());
        return 2;
    }
    unsigned width = 1920, height = 1200;
    if (const auto separator = size.find('x'); separator != std::string::npos) {
        const long parsedWidth = std::strtol(size.substr(0, separator).c_str(), nullptr, 10);
        const long parsedHeight = std::strtol(size.substr(separator + 1).c_str(), nullptr, 10);
        if (parsedWidth > 0 && parsedHeight > 0 && parsedWidth <= 8192 && parsedHeight <= 8192) {
            width = static_cast<unsigned>(parsedWidth);
            height = static_cast<unsigned>(parsedHeight);
        }
    }
    if (out.empty()) out = std::string("headless_") + pageName + ".png";
    return DumpPage(page, width, height, language, out) ? 0 : 1;
}
