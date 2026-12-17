// 文件用途：公共绘制命令与 gfx 绘制目标的图元对齐测试 —— 每个公共类型分别经公共命令路径与
// 对应的 Surface 调用各录制一次，再逐字段比较两份实例列表
// File purpose: the public drawing commands against the gfx drawing target — every public kind is recorded twice,
// once through the public command path and once through the matching Surface call, and the two instance lists are
// compared field by field.
#include "rendering/cmm_gfx.h"
#include "test_gfx_record.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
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

using cmm::gfx::Bitmap;
using cmm::gfx::BitmapHolder;
using cmm::gfx::Brush;
using cmm::gfx::BrushHolder;
using cmm::gfx::Color;
using cmm::gfx::Ellipse;
using cmm::gfx::RoundedRect;
using cmm::gfx::TextFormatHolder;
using cmm::rendering::GpuDrawBatch;
using Instance = cmm::rendering::GpuDrawBatch::Instance;

// 颜色往返的容差：公共命令带 8 位通道，gfx 画刷带浮点通道，二者只在 8 位折算处相差半个量化台阶。
// Tolerance for the colour round trip: public commands carry 8-bit channels while gfx brushes carry floats, so the
// two differ only by half a quantisation step.
constexpr float kColorEpsilon = 1.0f / 255.0f + 0.0001f;
// 几何容差：两条路径传入的是同一组浮点值，只允许折叠顺序造成的极小误差。
// Geometry tolerance: both paths receive the same float values, so only tiny folding differences are allowed.
constexpr float kGeometryEpsilon = 0.001f;

// 逐字段比较一个实例：边界、颜色、类型、描边与半径；不等时把差异写进 why。
// Compare one instance field by field — bounds, colour, kind, stroke and radius — and describe the first difference
// in why.
bool SameInstance(const Instance& left, const Instance& right, std::string& why) {
    char buffer[256]{};
    const auto geometry = [](float a, float b) { return std::fabs(a - b) <= kGeometryEpsilon; };
    const auto color = [](float a, float b) { return std::fabs(a - b) <= kColorEpsilon; };
    for (int i = 0; i < 4; ++i) {
        if (!geometry(left.bounds[i], right.bounds[i])) {
            std::snprintf(buffer, sizeof(buffer), "bounds[%d] %.4f vs %.4f", i, left.bounds[i], right.bounds[i]);
            why = buffer;
            return false;
        }
    }
    for (int i = 0; i < 4; ++i) {
        if (!color(left.color[i], right.color[i])) {
            std::snprintf(buffer, sizeof(buffer), "color[%d] %.4f vs %.4f", i, left.color[i], right.color[i]);
            why = buffer;
            return false;
        }
    }
    if (!geometry(left.params[0], right.params[0])) {
        std::snprintf(buffer, sizeof(buffer), "kind %.1f vs %.1f", left.params[0], right.params[0]);
        why = buffer;
        return false;
    }
    if (!geometry(left.params[1], right.params[1])) {
        std::snprintf(buffer, sizeof(buffer), "stroke %.4f vs %.4f", left.params[1], right.params[1]);
        why = buffer;
        return false;
    }
    if (!geometry(left.params[2], right.params[2])) {
        std::snprintf(buffer, sizeof(buffer), "radius %.4f vs %.4f", left.params[2], right.params[2]);
        why = buffer;
        return false;
    }
    return true;
}

// 两份记录的整体比较：先比实例数，再逐个比较内容。
// Compare two recordings as a whole: the instance count first, then each instance.
bool SameList(const char* name, const cmm::test::GfxRecord& commands, const cmm::test::GfxRecord& surface) {
    if (commands.Instances().size() != surface.Instances().size()) {
        std::fprintf(stderr, "[FAIL] %s: %zu command instances vs %zu surface instances\n", name,
                     commands.Instances().size(), surface.Instances().size());
        return false;
    }
    for (std::size_t i = 0; i < commands.Instances().size(); ++i) {
        std::string why;
        if (!SameInstance(commands.Instances()[i], surface.Instances()[i], why)) {
            std::fprintf(stderr, "[FAIL] %s: instance %zu differs (%s)\n", name, i, why.c_str());
            return false;
        }
    }
    return true;
}

BrushHolder MakeBrush(cmm::gfx::Surface& surface, const Color& color) {
    Brush* raw = nullptr;
    if (!surface.CreateSolidColorBrush(color, &raw) || !raw) return {};
    return BrushHolder(raw);
}

// 公共命令的颜色与画刷颜色成对给出，避免两条路径各自取整。
// The public command colour and the brush colour are provided in pairs so neither path rounds on its own.
struct Palette {
    CrimsonColorRGBA command{64, 128, 192, 224};
    Color brush{64.0f / 255.0f, 128.0f / 255.0f, 192.0f / 255.0f, 224.0f / 255.0f};
};

} // namespace

// 公共命令与 gfx 图元的逐类型对齐检查。
// Per-kind parity check between the public commands and the gfx primitives.
int TestApiGfxParity() {
    cmm::test::GfxRecord commands;   // 公共命令路径 / public command path
    cmm::test::GfxRecord surface;    // gfx 绘制目标路径 / gfx drawing-target path
    commands.Attach(128, 128);
    surface.Attach(128, 128);

    const Palette palette;
    auto commandBrush = MakeBrush(commands.surface, palette.brush);
    auto surfaceBrush = MakeBrush(surface.surface, palette.brush);
    CMM_EXPECT(commandBrush != nullptr && surfaceBrush != nullptr);

    // 每条用例把同一份几何分别写进两个批次。
    // Each case writes the same geometry into both batches.
    const auto compare = [&](const char* name) { return SameList(name, commands, surface); };
    const auto recordCommand = [&](const CrimsonDrawCommand& command) {
        return commands.batch.Append(&command, 1);
    };

    // 1. CRIMSON_DRAW_FILL_RECT → Surface::FillRectangle。
    // 1. CRIMSON_DRAW_FILL_RECT against Surface::FillRectangle.
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_FILL_RECT;
        command.left = 10.0f; command.top = 12.0f; command.right = 70.0f; command.bottom = 52.0f;
        command.color = palette.command;
        CMM_EXPECT(recordCommand(command));
        surface.surface.FillRectangle(cmm::gfx::MakeRect(10.0f, 12.0f, 70.0f, 52.0f), surfaceBrush.get());
        CMM_EXPECT(compare("CRIMSON_DRAW_FILL_RECT"));
    }

    // 2. CRIMSON_DRAW_RECT → Surface::DrawRectangle：描边宽度走 stroke_width / stroke 参数。
    // 2. CRIMSON_DRAW_RECT against Surface::DrawRectangle; the stroke width travels through the same parameter.
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_RECT;
        command.left = 10.0f; command.top = 12.0f; command.right = 70.0f; command.bottom = 52.0f;
        command.stroke_width = 1.5f;
        command.color = palette.command;
        CMM_EXPECT(recordCommand(command));
        surface.surface.DrawRectangle(cmm::gfx::MakeRect(10.0f, 12.0f, 70.0f, 52.0f), surfaceBrush.get(), 1.5f);
        CMM_EXPECT(compare("CRIMSON_DRAW_RECT"));
    }

    // 3. CRIMSON_DRAW_FILL_ROUNDED_RECT → Surface::FillRoundedRectangle，圆角半径一致。
    // 3. CRIMSON_DRAW_FILL_ROUNDED_RECT against Surface::FillRoundedRectangle with the same corner radius.
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_FILL_ROUNDED_RECT;
        command.left = 10.0f; command.top = 12.0f; command.right = 70.0f; command.bottom = 52.0f;
        command.radius = 6.0f;
        command.color = palette.command;
        CMM_EXPECT(recordCommand(command));
        surface.surface.FillRoundedRectangle(
            cmm::gfx::MakeRoundedRect(cmm::gfx::MakeRect(10.0f, 12.0f, 70.0f, 52.0f), 6.0f, 6.0f),
            surfaceBrush.get());
        CMM_EXPECT(compare("CRIMSON_DRAW_FILL_ROUNDED_RECT"));
    }

    // 4. CRIMSON_DRAW_ROUNDED_RECT → Surface::DrawRoundedRectangle（命令路径把半径限制到半宽半高，
    // 用例取小于该上限的半径使两条路径记录同一个值）。
    // 4. CRIMSON_DRAW_ROUNDED_RECT against Surface::DrawRoundedRectangle; the command path clamps the radius to half
    // the shorter side, so the case stays under that bound and both paths record the same value.
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_ROUNDED_RECT;
        command.left = 10.0f; command.top = 12.0f; command.right = 70.0f; command.bottom = 52.0f;
        command.radius = 6.0f;
        command.stroke_width = 1.5f;
        command.color = palette.command;
        CMM_EXPECT(recordCommand(command));
        surface.surface.DrawRoundedRectangle(
            cmm::gfx::MakeRoundedRect(cmm::gfx::MakeRect(10.0f, 12.0f, 70.0f, 52.0f), 6.0f, 6.0f),
            surfaceBrush.get(), 1.5f);
        CMM_EXPECT(compare("CRIMSON_DRAW_ROUNDED_RECT"));
    }

    // 5. CRIMSON_DRAW_FILL_ELLIPSE → Surface::FillEllipse：命令的包围框与中心加半径描述同一椭圆。
    // 5. CRIMSON_DRAW_FILL_ELLIPSE against Surface::FillEllipse; the command's box and the centre-plus-radius form
    // describe the same ellipse.
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_FILL_ELLIPSE;
        command.left = 10.0f; command.top = 12.0f; command.right = 70.0f; command.bottom = 52.0f;
        command.color = palette.command;
        CMM_EXPECT(recordCommand(command));
        surface.surface.FillEllipse(cmm::gfx::MakeEllipse({40.0f, 32.0f}, 30.0f, 20.0f), surfaceBrush.get());
        CMM_EXPECT(compare("CRIMSON_DRAW_FILL_ELLIPSE"));
    }

    // 6. CRIMSON_DRAW_ELLIPSE → Surface::DrawEllipse。
    // 6. CRIMSON_DRAW_ELLIPSE against Surface::DrawEllipse.
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_ELLIPSE;
        command.left = 10.0f; command.top = 12.0f; command.right = 70.0f; command.bottom = 52.0f;
        command.stroke_width = 1.5f;
        command.color = palette.command;
        CMM_EXPECT(recordCommand(command));
        surface.surface.DrawEllipse(cmm::gfx::MakeEllipse({40.0f, 32.0f}, 30.0f, 20.0f), surfaceBrush.get(), 1.5f);
        CMM_EXPECT(compare("CRIMSON_DRAW_ELLIPSE"));
    }

    // 7. CRIMSON_DRAW_LINE → Surface::DrawLine：两端点同时是包围框的左上与右下。
    // 7. CRIMSON_DRAW_LINE against Surface::DrawLine; the two endpoints double as the box corners.
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_LINE;
        command.left = 10.0f; command.top = 20.0f; command.right = 60.0f; command.bottom = 50.0f;
        command.stroke_width = 2.0f;
        command.color = palette.command;
        CMM_EXPECT(recordCommand(command));
        surface.surface.DrawLine(cmm::gfx::MakePoint(10.0f, 20.0f), cmm::gfx::MakePoint(60.0f, 50.0f),
                                 surfaceBrush.get(), 2.0f);
        CMM_EXPECT(compare("CRIMSON_DRAW_LINE"));
    }

    // 8. CRIMSON_DRAW_FILL_RECT_GRADIENT → Surface::FillGradient：色标落在颜色与纹理字段，轴向落在 params[2]。
    // 8. CRIMSON_DRAW_FILL_RECT_GRADIENT against Surface::FillGradient; the stops land in colour and texture and the
    // axis in params[2].
    {
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_FILL_RECT_GRADIENT;
        command.left = 10.0f; command.top = 12.0f; command.right = 70.0f; command.bottom = 52.0f;
        command.color = palette.command;
        command.color_secondary = {200, 100, 40, 255};
        command.gradient_vertical = 1.0f;
        CMM_EXPECT(recordCommand(command));
        surface.surface.FillGradient(cmm::gfx::MakeRect(10.0f, 12.0f, 70.0f, 52.0f), palette.brush,
                                     {200.0f / 255.0f, 100.0f / 255.0f, 40.0f / 255.0f, 1.0f}, true);
        CMM_EXPECT(compare("CRIMSON_DRAW_FILL_RECT_GRADIENT"));
        // 渐变终点色标单独比较：它保存在纹理字段里。
        // The second stop is compared separately because it lives in the texture field.
        CMM_EXPECT(commands.Instances().size() == 1 && surface.Instances().size() == 1);
        for (int i = 0; i < 4; ++i) {
            CMM_EXPECT(std::fabs(commands.Instances()[0].texture[i] - surface.Instances()[0].texture[i]) <=
                       kColorEpsilon);
            CMM_EXPECT(std::fabs(commands.Instances()[0].params[2] - surface.Instances()[0].params[2]) <=
                       kGeometryEpsilon);
        }
    }

    // 9. CRIMSON_DRAW_PATH_FILL → Surface::FillPath：同一组点经耳切后应得到同一批三角形。
    // 9. CRIMSON_DRAW_PATH_FILL against Surface::FillPath; one point list ear clips into the same triangles.
    {
        const CrimsonPathPoint triangle[] = {{10.0f, 10.0f}, {54.0f, 20.0f}, {24.0f, 54.0f}};
        const cmm::gfx::Point samePoints[] = {{10.0f, 10.0f}, {54.0f, 20.0f}, {24.0f, 54.0f}};
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_PATH_FILL;
        command.left = 10.0f; command.top = 10.0f; command.right = 54.0f; command.bottom = 54.0f;
        command.color = palette.command;
        command.path_points = triangle;
        command.path_point_count = 3;
        CMM_EXPECT(recordCommand(command));
        surface.surface.FillPath(samePoints, 3, surfaceBrush.get());
        CMM_EXPECT(compare("CRIMSON_DRAW_PATH_FILL"));
        // 三角形路径的实例类型固定为 kind 7。
        // The triangle path always records kind 7.
        CMM_EXPECT(commands.Instances().size() == 1);
        CMM_EXPECT(cmm::test::Near(commands.Instances()[0].params[0], 7.0f));
    }

    // 10. CRIMSON_DRAW_PATH_STROKE → Surface::DrawPath：逐段线段加圆头连接与端帽。
    // 10. CRIMSON_DRAW_PATH_STROKE against Surface::DrawPath; one segment per edge plus round joins and caps.
    {
        const CrimsonPathPoint polyline[] = {{12.0f, 48.0f}, {32.0f, 16.0f}, {52.0f, 48.0f}};
        const cmm::gfx::Point samePoints[] = {{12.0f, 48.0f}, {32.0f, 16.0f}, {52.0f, 48.0f}};
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_PATH_STROKE;
        command.left = 12.0f; command.top = 16.0f; command.right = 52.0f; command.bottom = 48.0f;
        command.stroke_width = 6.0f;
        command.color = palette.command;
        command.path_points = polyline;
        command.path_point_count = 3;
        CMM_EXPECT(recordCommand(command));
        surface.surface.DrawPath(samePoints, 3, surfaceBrush.get(), 6.0f, false);
        CMM_EXPECT(compare("CRIMSON_DRAW_PATH_STROKE"));
        // 两段线段加三个圆：一个圆头连接、两个端帽。
        // Two segments plus three discs: one round join and two caps.
        CMM_EXPECT(commands.Instances().size() == 5);
    }

    // 11. CRIMSON_DRAW_BGRA 与 Surface::DrawBitmap 只对齐包围框与颜色：命令路径把像素放进字形图集（kind 3），
    // 宿主路径放进常驻界面图集（kind 6）。两者不是同一个上传策略，因此这里断言差异而不是假装相等。
    // 11. CRIMSON_DRAW_BGRA and Surface::DrawBitmap align on bounds and colour only: the command path uploads the
    // pixels into the glyph atlas (kind 3) while the host path uses the resident UI atlas (kind 6). They are
    // different upload strategies, so the test asserts that difference instead of pretending they match.
    {
        const std::uint8_t pixel[4]{0, 255, 0, 255};
        commands.Begin();
        surface.Begin();
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_BGRA;
        command.left = 10.0f; command.top = 12.0f; command.right = 42.0f; command.bottom = 44.0f;
        command.pixels = pixel;
        command.pixel_width = 1;
        command.pixel_height = 1;
        command.stride = 4;
        command.byte_count = 4;
        CMM_EXPECT(recordCommand(command));
        Bitmap* raw = nullptr;
        CMM_EXPECT(surface.surface.CreateBitmapFromPixels(pixel, 1, 1, 4, &raw));
        BitmapHolder bitmap(raw);
        surface.surface.DrawBitmap(bitmap.get(), cmm::gfx::MakeRect(10.0f, 12.0f, 42.0f, 44.0f));
        CMM_EXPECT(commands.Instances().size() == 1 && surface.Instances().size() == 1);
        const auto& commandInstance = commands.Instances()[0];
        const auto& surfaceInstance = surface.Instances()[0];
        for (int i = 0; i < 4; ++i)
            CMM_EXPECT(std::fabs(commandInstance.bounds[i] - surfaceInstance.bounds[i]) <= kGeometryEpsilon);
        for (int i = 0; i < 4; ++i)
            CMM_EXPECT(std::fabs(commandInstance.color[i] - surfaceInstance.color[i]) <= kColorEpsilon);
        CMM_EXPECT(cmm::test::Near(commandInstance.params[0], 3.0f));   // 字形图集
        CMM_EXPECT(cmm::test::Near(surfaceInstance.params[0], 6.0f));   // 常驻界面图集
    }

    // 12. 文本：CRIMSON_DRAW_TEXT_UTF8 / CRIMSON_DRAW_TEXT_WIDE 与 Surface::DrawText 都产出 kind 4 字形实例，
    // 但命令路径按行自行排版（AddText），宿主路径走 TextLayout（AddLayout），字形位置因此不逐点相同。
    // 没有系统字体时这里显式说明，而不是静默跳过。
    // 12. Text: CRIMSON_DRAW_TEXT_UTF8 and CRIMSON_DRAW_TEXT_WIDE against Surface::DrawText. Both emit kind 4 glyph
    // instances, but the command path lays lines out itself (AddText) while the host path goes through TextLayout
    // (AddLayout), so glyph positions do not match point for point. Without a system font this is stated explicitly
    // rather than skipped silently.
    {
        if (!commands.font || !surface.font) {
            std::printf("[NOTE] TestApiGfxParity: text parity needs a system font; "
                        "CRIMSON_DRAW_TEXT_UTF8/WIDE glyph comparison was not exercised\n");
        } else {
            TextFormatHolder format = cmm::gfx::CreateTextFormat();
            CMM_EXPECT(format != nullptr);
            format->SetFontSize(18.0f);
            // 字形颜色经 CrimsonDrawTextParams 传入，两条路径因此拿到同一个颜色。
            // The glyph colour travels through CrimsonDrawTextParams so both paths receive the same one.
            CrimsonDrawTextParams style{};
            style.font_size = 18.0f;
            style.color = &palette.command;
            for (int wide = 0; wide < 2; ++wide) {
                commands.Begin();
                surface.Begin();
                CrimsonDrawCommand command{};
                command.kind = wide ? CRIMSON_DRAW_TEXT_WIDE : CRIMSON_DRAW_TEXT_UTF8;
                command.left = 8.0f; command.top = 8.0f; command.right = 120.0f; command.bottom = 40.0f;
                command.color = palette.command;
                command.text_style = &style;
                if (wide) command.wide = L"Parity";
                else command.utf8 = "Parity";
                CMM_EXPECT(recordCommand(command));
                surface.surface.DrawText(L"Parity", format.get(),
                                         cmm::gfx::MakeRect(8.0f, 8.0f, 120.0f, 40.0f), surfaceBrush.get());
                // 两条路径都产出字形实例，颜色一致；位置与个数不保证相同（排版实现不同）。
                // Both paths emit glyph instances with the same colour; counts and positions are not guaranteed,
                // because the two layout implementations differ.
                CMM_EXPECT(!commands.Instances().empty() && !surface.Instances().empty());
                for (const auto& instance : commands.Instances())
                    CMM_EXPECT(cmm::test::Near(instance.params[0], 4.0f));
                for (const auto& instance : surface.Instances())
                    CMM_EXPECT(cmm::test::Near(instance.params[0], 4.0f));
                for (int i = 0; i < 4; ++i)
                    CMM_EXPECT(std::fabs(commands.Instances()[0].color[i] - surface.Instances()[0].color[i]) <=
                               kColorEpsilon);
            }
        }
    }

    std::printf("[PASS] TestApiGfxParity\n");
    return 0;
}
