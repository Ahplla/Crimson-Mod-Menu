// 文件用途：设置列表页的公共命令路径验证 —— 同一页分别按私有发射与公共命令记录两次，
// 先逐字节比较实例列表，再用参考光栅器比较像素，并报告公共命令的覆盖与缺口
// File purpose: verification of the settings list page on the public command route — the same page is recorded
// twice, once through the private emitter and once through public commands, then the instance lists are compared
// byte by byte and the pixels through the reference rasterizer, with the public coverage and gaps reported
#include "overlay/cmm_overlay_assets.h"
#include "overlay/cmm_overlay_input.h"
#include "overlay/ui/cmm_ui_controller.h"
#include "overlay/ui/cmm_ui_widgets.h"
#include "cmm_headless_render.h"
#include "test_gfx_record.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace cmm::ui {
// 布局访问器：ComputeLayout 是私有成员，测试通过友元读取本帧的行布局。
// Layout accessor: ComputeLayout is private, so the test reads this frame's row layout through friendship.
struct PublicPageRouteTestAccess {
    static void Layout(UiController& controller, const ViewportMetrics& viewport) {
        controller.ComputeLayout(viewport, cmm::InputDevice::KeyboardMouse, "eng");
    }
};
} // namespace cmm::ui

namespace {

using cmm::rendering::GpuDrawBatch;
using Instance = GpuDrawBatch::Instance;

// 断言宏：条件不成立时打印表达式、文件与行号，并让当前测试返回 1
// Assertion macro: on failure prints the expression, file and line, and makes the current test return 1
#define PAGE_EXPECT(cond)                                                                     \
    do {                                                                                      \
        if (!(cond)) {                                                                        \
            std::fprintf(stderr, "Assertion failed: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
            return 1;                                                                         \
        }                                                                                     \
    } while (0)

// 逐字节比较两份实例列表；不同时把第一处差异写进 why。
// Compare two instance lists byte by byte and describe the first difference in why.
bool SameInstances(const std::vector<Instance>& left, const std::vector<Instance>& right, std::string& why) {
    if (left.size() != right.size()) {
        char buffer[128]{};
        std::snprintf(buffer, sizeof(buffer), "%zu instances vs %zu", left.size(), right.size());
        why = buffer;
        return false;
    }
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (std::memcmp(&left[i], &right[i], sizeof(Instance)) == 0) continue;
        char buffer[224]{};
        std::snprintf(buffer, sizeof(buffer),
                      "instance %zu differs: bounds %.3f %.3f %.3f %.3f vs %.3f %.3f %.3f %.3f, kind %.1f vs %.1f",
                      i, left[i].bounds[0], left[i].bounds[1], left[i].bounds[2], left[i].bounds[3],
                      right[i].bounds[0], right[i].bounds[1], right[i].bounds[2], right[i].bounds[3],
                      left[i].params[0], right[i].params[0]);
        why = buffer;
        return false;
    }
    return true;
}

// 像素差异：不同像素数与最大通道差，报告实际差值而不是印象。
// Pixel difference: the number of differing pixels and the largest channel delta, so the report carries a measured
// number instead of an impression.
struct PixelDiff {
    std::size_t differing = 0;
    unsigned maxDelta = 0;
    std::size_t total = 0;
};

PixelDiff ComparePixels(const std::vector<std::uint8_t>& left, const std::vector<std::uint8_t>& right) {
    PixelDiff diff;
    diff.total = left.size() / 4u;
    if (left.size() != right.size()) return diff;
    for (std::size_t i = 0; i + 3 < left.size(); i += 4) {
        unsigned delta = 0;
        for (int channel = 0; channel < 4; ++channel)
            delta = (std::max)(delta,
                               static_cast<unsigned>(std::abs(int(left[i + channel]) - int(right[i + channel]))));
        if (!delta) continue;
        ++diff.differing;
        diff.maxDelta = (std::max)(diff.maxDelta, delta);
    }
    return diff;
}

// 页面固定装置：绘制目标、字体栈、控制器、主题与一份设置列表行集合。
// Page fixture: the drawing target, font stack, controller, theme and one set of settings rows.
struct PageFixture {
    cmm::test::GfxRecord record;
    cmm::ui::UiController controller;
    cmm::ui::ViewportMetrics viewport{};
    cmm::ui::RenderContext ctx{};
    bool ready = false;

    bool Build(float scrollOffset) {
        using namespace cmm::ui;
        record.Attach(1920, 1080);
        viewport = ComputeViewportMetrics(1920.0f, 1080.0f);
        if (!controller.Initialize(&record.surface, GetModuleHandleW(nullptr))) return false;
        controller.GetTheme().EnsureResources(&record.surface, GetModuleHandleW(nullptr), "eng");
        auto& model = controller.TestModel();
        model.visibleListHeight = viewport.ListHeight();
        cmm::ui::PublicPageRouteTestAccess::Layout(controller, viewport);

        // 行集合覆盖分节标题、开关、数值、滑条、枚举、按钮与长说明，页面因此同时用到椭圆圆点、
        // 渐变淡出线、圆角底框、图集图标与带阴影文字。
        // The row set covers section headers, toggles, numbers, sliders, enums, buttons and long descriptions, so the
        // page exercises ellipse dots, gradient fade lines, rounded plates, atlas icons and shadowed text at once.
        const auto make = [](RowKind kind, const char* key, const char* title, CrimsonControlType control) {
            DisplayRow row;
            row.kind = kind;
            row.item.key = key;
            row.item.title = title;
            row.item.control_type = control;
            row.title_utf8 = title;
            row.desc_utf8 = "Reference description for this row";
            return row;
        };
        std::vector<DisplayRow> rows;
        DisplayRow section = make(RowKind::Section, "general", "General", CRIMSON_CONTROL_BUTTON);
        section.collapsible = true;
        section.expanded = true;
        rows.push_back(section);
        DisplayRow toggle = make(RowKind::Toggle, "enabled", "Enable overlay", CRIMSON_CONTROL_TOGGLE);
        toggle.item.current_value.bool_val = 1;
        rows.push_back(toggle);
        rows.push_back(make(RowKind::Number, "scale", "Interface scale", CRIMSON_CONTROL_NUMBER));
        rows.push_back(make(RowKind::Slider, "opacity", "Panel opacity", CRIMSON_CONTROL_SLIDER));
        DisplayRow enumerate = make(RowKind::EnumButton, "quality", "Quality", CRIMSON_CONTROL_ENUM_BUTTON);
        enumerate.item.options = {"Low", "Balanced", "High"};
        enumerate.item.current_value.int_val = 1;
        rows.push_back(enumerate);
        rows.push_back(make(RowKind::Button, "reset", "Reset configuration", CRIMSON_CONTROL_BUTTON));
        DisplayRow longText = make(RowKind::LongText, "notes", "Notes", CRIMSON_CONTROL_BUTTON);
        longText.desc_utf8 = "A longer description block that wraps over a few lines to exercise body text.";
        rows.push_back(longText);
        DisplayRow header = make(RowKind::ModHeader, "mod", "Crimson Mod Menu", CRIMSON_CONTROL_BUTTON);
        header.subtitle_utf8 = "1.0.0 by maintainers";
        rows.push_back(header);
        // 追加足够多的普通行让列表越过视口，滚动后首行被裁剪，裁剪状态因此真正生效。
        // Add enough plain rows to overflow the viewport, so scrolling clips the first row and the clip state matters.
        for (int i = 0; i < 16; ++i) {
            DisplayRow filler = make(RowKind::Toggle, ("filler_" + std::to_string(i)).c_str(),
                                     ("Filler option " + std::to_string(i)).c_str(), CRIMSON_CONTROL_TOGGLE);
            filler.item.current_value.bool_val = i & 1;
            rows.push_back(filler);
        }
        model.rows = std::move(rows);
        model.inDetail = true;
        model.selectedRowIndex = 1;
        model.scrollOffset = model.targetScrollOffset = scrollOffset;
        model.isDraggingScrollbar = false;
        cmm::ui::PublicPageRouteTestAccess::Layout(controller, viewport);

        ctx = RenderContext{};
        ctx.dc = &record.surface;
        ctx.theme = &controller.GetTheme();
        ctx.model = &model;
        ctx.viewport = viewport;
        ctx.device = cmm::InputDevice::KeyboardMouse;
        ctx.langCode = "eng";
        ctx.mouseX = 300.0f;
        ctx.mouseY = model.rows.size() > 2 ? model.rows[2].bounds.top + 8.0f : 200.0f;
        ctx.hoverAlpha = 0.6f;
        ctx.focusPulse = 1.0f;
        ctx.focusLineAlpha = 1.0f;
        ctx.openAlpha = 1.0f;
        ready = true;
        return true;
    }

    // 按当前兼容开关渲染一帧，取出实例列表与像素。
    // Render one frame under the current compatibility switch and return its instances and pixels.
    bool Render(std::vector<Instance>& instances, std::vector<std::uint8_t>& pixels) {
        cmm::test::HeadlessTarget target;
        target.Resize(1920, 1080);
        target.Clear(0, 0, 0, 0);
        record.Begin();
        record.surface.Clear({0, 0, 0, 0});
        cmm::ui::Widgets::RenderSettingList(ctx);
        instances = record.Instances();
        if (!record.batch.AcceptedAll()) return false;
        if (!target.Draw(record.batch)) return false;
        pixels = target.Pixels();
        return true;
    }
};

// 一页的公共命令覆盖报告；每次比较都打印数字，失败时看到的是同一个数。
// The public coverage report for one page; every comparison prints the numbers, and a failure shows the same ones.
void ReportCoverage(const char* label, const cmm::gfx::PublicRouteStats& stats, std::size_t instances) {
    std::printf("[ROUTE] %s: commands=%u shapes=%u clips=%u gaps=%u (bitmap=%u text=%u shape=%u) instances=%zu\n",
                label, stats.commands, stats.shapes, stats.clips, stats.gaps, stats.gapBitmap, stats.gapText,
                stats.gapShape, instances);
}

// 一个场景：滚动量不同，裁剪对内容的作用也不同。
// One scenario: the scroll amount changes how much the clip actually cuts.
int CheckScenario(const char* label, float scrollOffset) {
    PageFixture fixture;
    PAGE_EXPECT(fixture.Build(scrollOffset));

    // 关闭兼容开关时页面回到纯私有发射，这就是改动前的记录。
    // With the compatibility switch off the page records entirely through the private emitter, which is the record
    // before this change.
    cmm::gfx::Surface::SetPublicRouteEnabled(false);
    std::vector<Instance> privateInstances;
    std::vector<std::uint8_t> privatePixels;
    PAGE_EXPECT(fixture.Render(privateInstances, privatePixels));
    PAGE_EXPECT(!fixture.record.surface.PublicRouteActive());

    // 打开后同一页发出公共命令；位图与文字按缺口计数并仍按私有路径发射。
    // With it on the same page emits public commands while bitmaps and text count gaps and keep the private emitter.
    cmm::gfx::Surface::SetPublicRouteEnabled(true);
    std::vector<Instance> routedInstances;
    std::vector<std::uint8_t> routedPixels;
    PAGE_EXPECT(fixture.Render(routedInstances, routedPixels));
    PAGE_EXPECT(!fixture.record.surface.PublicRouteActive());

    const auto stats = cmm::ui::Widgets::SettingListRouteStats();
    ReportCoverage(label, stats, routedInstances.size());
    // 公共命令必须真的发出去了，否则这次比较没有意义。
    // Public commands must actually go out, otherwise the comparison proves nothing.
    PAGE_EXPECT(stats.commands > 0);
    PAGE_EXPECT(stats.shapes > 0);
    // 页面在裁剪作用域内绘制，压入与弹出都要走公共裁剪状态。
    // The page draws inside a clip scope, so both the push and the pop must travel as public clip state.
    PAGE_EXPECT(stats.clips >= 2);
    // 位图与文字是已记录的缺口，必须被统计到。
    // Bitmaps and text are recorded gaps and must be counted.
    PAGE_EXPECT(stats.gapBitmap > 0);
    PAGE_EXPECT(stats.gapText > 0);

    std::string why;
    if (!SameInstances(privateInstances, routedInstances, why)) {
        std::fprintf(stderr, "[FAIL] %s: instance diff (%s)\n", label, why.c_str());
        return 1;
    }
    const auto diff = ComparePixels(privatePixels, routedPixels);
    std::printf("[DIFF] %s: %zu of %zu pixels differ, max channel delta %u\n", label, diff.differing, diff.total,
                diff.maxDelta);
    PAGE_EXPECT(diff.differing == 0 && diff.maxDelta == 0);
    std::printf("[PASS] PublicPageRoute %s\n", label);
    return 0;
}

} // namespace

// 设置列表页的公共命令路径验证：实例逐字节相同、像素逐点相同，并报告覆盖与缺口。
// Public command verification of the settings list page: identical instances byte for byte, identical pixels point
// for point, with coverage and gaps reported.
int TestPublicPageRoute() {
    // 第一场景：顶部未滚动，行集合完整落在列表视口内。
    // First scenario: scrolled to the top, the row set sits inside the list viewport.
    if (CheckScenario("settings-top", 0.0f) != 0) return 1;
    // 第二场景：滚动后首行被列表裁剪切掉，裁剪状态因此真正参与绘制。
    // Second scenario: after scrolling, the clip cuts the first row, so the clip state really takes part.
    if (CheckScenario("settings-scrolled", 120.0f) != 0) return 1;
    cmm::gfx::Surface::SetPublicRouteEnabled(true);
    return 0;
}
