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
        char buffer[4096]{};
        int used = std::snprintf(buffer, sizeof(buffer), "instance %zu differs:", i);
        // 逐浮点字段打印，任何新加的实例字段都会出现在这里。
        // Print every float field so any field the instance gains shows up here.
        const float* leftFields = reinterpret_cast<const float*>(&left[i]);
        const float* rightFields = reinterpret_cast<const float*>(&right[i]);
        const std::size_t floatCount = sizeof(Instance) / sizeof(float);
        for (std::size_t f = 0; f < floatCount && used > 0 && std::size_t(used) < sizeof(buffer); ++f) {
            if (leftFields[f] == rightFields[f]) continue;
            used += std::snprintf(buffer + used, sizeof(buffer) - std::size_t(used), " [f%zu] %.4f/%.4f",
                                  f, double(leftFields[f]), double(rightFields[f]));
        }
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
        second.Attach(1920, 1080);
        third.Attach(1920, 1080);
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
        header.modVersion = L"v1.0.0";
        header.modAuthor = scrollOffset > 0 ? L"Alice, Bob, Charlie, Dana, Eloise, Gabriel" : L"maintainers";
        header.modAuthorStartTick = 1000;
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
        ctx.frameTick = 4000;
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

    // 每一遍渲染各自持有批次与图集：第二遍不会命中第一遍留下的图集位置，比较因此公平。
    // Each pass owns its batch and atlases, so the second pass cannot inherit atlas positions from the first and the
    // comparison stays fair.
    cmm::test::GfxRecord second;
    cmm::test::GfxRecord third;

    bool Render(cmm::test::GfxRecord& target, std::vector<Instance>& instances,
                std::vector<std::uint8_t>& pixels) {
        cmm::test::HeadlessTarget headless;
        headless.Resize(1920, 1080);
        headless.Clear(0, 0, 0, 0);
        // 批次需要与主题排版使用同一套字体，公共文字路线才有资格绘制。
        // Use the theme's faces on the target too so the public text route is eligible.
        auto* itemFormat = controller.GetTheme().FormatItem();
        auto* pageFonts = itemFormat ? itemFormat->Fonts() : nullptr;
        if (!pageFonts || !pageFonts->Font(0)) return false;
        target.batch.Begin(pageFonts->Font(0));
        target.surface.Attach(&target.batch, pageFonts, target.width, target.height);
        target.surface.Clear({0, 0, 0, 0});
        auto frame = ctx;
        frame.dc = &target.surface;
        cmm::ui::Widgets::RenderSettingList(frame);
        instances = target.Instances();
        if (!target.batch.AcceptedAll()) return false;
        if (!headless.Draw(target.batch)) return false;
        pixels = headless.Pixels();
        return true;
    }
};

// 一页的公共命令覆盖报告；每次比较都打印数字，失败时看到的是同一个数。
// The public coverage report for one page; every comparison prints the numbers, and a failure shows the same ones.
void ReportCoverage(const char* label, const cmm::gfx::PublicRouteStats& stats, std::size_t instances) {
    std::printf("[ROUTE] %s: commands=%u shapes=%u images=%u texts=%u clips=%u gaps=%u (bitmap=%u text=%u shape=%u) instances=%zu\n",
                label, stats.commands, stats.shapes, stats.images, stats.texts, stats.clips, stats.gaps,
                stats.gapBitmap, stats.gapText, stats.gapShape, instances);
}

// 一个场景：滚动量不同，裁剪对内容的作用也不同。
// One scenario: the scroll amount changes how much the clip actually cuts.
int CheckScenario(const char* label, float scrollOffset) {
    PageFixture fixture;
    PAGE_EXPECT(fixture.Build(scrollOffset));

    // 第一段：关闭公共路径，得到改动前的记录与像素。
    // First pass: public route closed, giving the record and pixels from before this change.
    cmm::gfx::Surface::SetPublicRouteEnabled(false);
    cmm::gfx::Surface::SetPublicRouteText(false);
    std::vector<Instance> privateInstances;
    std::vector<std::uint8_t> privatePixels;
    PAGE_EXPECT(fixture.Render(fixture.record, privateInstances, privatePixels));
    // 私有路径不经过提供者，因此这里的计数应为 0；第二段的增量才是登记发生的次数。
    // The private path never consults the provider, so this count should be zero; the increment in the second pass is
    // how many registrations actually happened.
    const auto callsAfterPrivate = cmm::gfx::Surface::ImageProviderCalls();
    std::printf("[IMAGE] %s: provider calls after private pass=%llu\n", label,
                (unsigned long long)callsAfterPrivate);
    const auto callsBeforeRouted = callsAfterPrivate;

    // 第二段：图形与裁剪走公共命令，位图与文字仍是缺口，按私有路径发射。
    // Second pass: shapes and clips travel as public commands while bitmaps and text stay gaps on the private path.
    cmm::gfx::Surface::SetPublicRouteEnabled(true);
    cmm::gfx::Surface::SetPublicRouteText(false);
    std::vector<Instance> routedInstances;
    std::vector<std::uint8_t> routedPixels;
    // 图集修订快照：修订增量与提供者调用增量之差，就是“没有经由提供者发生的登记”——
    // 清空重排每次额外 +1（src/rendering/cmm_gpu_draw.cpp:1691），私有回退登记也只加修订不调提供者。
    // Ui atlas revision snapshot: the gap between the revision delta and the provider-call delta counts
    // registrations that did not come through the provider — each repack adds an extra +1
    // (src/rendering/cmm_gpu_draw.cpp:1691), and a private-path fallback registration bumps the revision only.
    const auto revisionBeforeRouted = fixture.second.batch.UiRevision();
    PAGE_EXPECT(fixture.Render(fixture.second, routedInstances, routedPixels));
    const auto stats = cmm::ui::Widgets::SettingListRouteStats();
    ReportCoverage(label, stats, routedInstances.size());
    PAGE_EXPECT(stats.commands > 0);
    PAGE_EXPECT(stats.shapes > 0);
    PAGE_EXPECT(stats.clips >= 2);
    // 位图现在走常驻图像命令，因此断言图像命令真的发出了；仍留在私有路径的位图只报告不硬性要求。
    // Bitmaps now travel as resident image commands, so assert those commands really went out; bitmaps still on the
    // private path are reported, not asserted.
    PAGE_EXPECT(stats.images > 0);
    PAGE_EXPECT(stats.gapText > 0);

    std::string why;
    if (!SameInstances(privateInstances, routedInstances, why)) {
        std::fprintf(stderr, "[FAIL] %s: instance diff (%s)\n", label, why.c_str());
        return 1;
    }
    const auto routedDiff = ComparePixels(privatePixels, routedPixels);
    std::printf("[DIFF] %s: shapes+clips public -> %zu of %zu pixels differ, max channel delta %u\n", label,
                routedDiff.differing, routedDiff.total, routedDiff.maxDelta);
    PAGE_EXPECT(routedDiff.differing == 0 && routedDiff.maxDelta == 0);

    // 提供者调用计数：第一帧登记，第二帧不应再索取像素，实例也应与第一帧逐字节相同。
    // 这就是“登记一次，之后每帧一条命令”的证据，而不是从批次代码里读出来的断言。
    // Provider invocation count: the first frame registers, the second must not ask for pixels again and its
    // instances must match the first frame byte for byte. That is the evidence for "registered once, then one command
    // per frame" instead of a claim read out of the batch code.
    const auto callsAfterFirst = cmm::gfx::Surface::ImageProviderCalls();
    const auto revisionAfterFirst = fixture.second.batch.UiRevision();
    std::vector<Instance> secondFrameInstances;
    std::vector<std::uint8_t> secondFramePixels;
    PAGE_EXPECT(fixture.Render(fixture.second, secondFrameInstances, secondFramePixels));
    const auto callsAfterSecond = cmm::gfx::Surface::ImageProviderCalls();
    const auto revisionAfterSecond = fixture.second.batch.UiRevision();
    std::string frameWhy;
    const bool frameSame = SameInstances(routedInstances, secondFrameInstances, frameWhy);
    std::printf("[IMAGE] %s: provider calls first routed frame=%llu second frame=%llu, instances %zu vs %zu %s\n", label,
                (unsigned long long)(callsAfterFirst - callsBeforeRouted),
                (unsigned long long)(callsAfterSecond - callsAfterFirst),
                routedInstances.size(), secondFrameInstances.size(), frameSame ? "identical" : "differ");
    // 修订增量与提供者调用增量要分开读：帧边界重排在 Begin 里给修订 +1（cmm_gpu_draw.cpp 的 uiRepackPending_ 分支），
    // 而一次被跳过的登记（图集满）给调用 +1 却不给修订——两者在“修订减调用”里会互相抵消，所以该差值不能单独证明没有重排。
    // Read the revision delta and the provider-call delta separately: a boundary repack adds +1 to the revision inside
    // Begin()'s uiRepackPending_ branch, while a skipped registration (atlas full) adds +1 to calls and nothing to the
    // revision — the two cancel in "revision minus calls", so that difference alone cannot prove no repack happened.
    std::printf("[IMAGE] %s: ui revision delta first=%llu second=%llu, revision minus provider calls first=%lld second=%lld\n",
                label,
                (unsigned long long)(revisionAfterFirst - revisionBeforeRouted),
                (unsigned long long)(revisionAfterSecond - revisionAfterFirst),
                (long long)((revisionAfterFirst - revisionBeforeRouted) - (callsAfterFirst - callsBeforeRouted)),
                (long long)((revisionAfterSecond - revisionAfterFirst) - (callsAfterSecond - callsAfterFirst)));
    if (!frameSame) std::printf("[IMAGE] %s: second frame difference: %s\n", label, frameWhy.c_str());

    // 属性重述（代替原来的 callsAfterSecond == callsAfterFirst）：
    // (1) 第一帧画的每一条图像都必须真正登记进图集——每次提供者调用都要换来一次修订 +1；
    // (2) 第二帧不得再向提供者索取任何像素，修订也不得移动（不重登记、不帧边界重排）；
    // (3) 两帧实例逐字节相同（上面的 frameSame）。
    // 页面在两帧之间不创建任何位图：行图标按 (行, 绘制面) 缓存（AcquireRowIconBitmap），主题与图集资源只在
    // Build 里加载一次，设置列表路径上没有逐帧 CreateBitmap——所以第二帧的任何提供者调用都必然是对第一帧
    // 已登记标识的重取，而不是新标识首次出现。
    // Restated property (replacing the bare callsAfterSecond == callsAfterFirst):
    // (1) every image frame 1 draws must actually register — each provider call must buy one revision +1;
    // (2) frame 2 must not ask the provider for anything and must not move the revision (no re-registration,
    //     no boundary repack);
    // (3) both frames' instances are byte-identical (frameSame above).
    // The page creates no bitmaps between the two frames: row icons are cached per (row, target) in
    // AcquireRowIconBitmap, theme and atlas resources load once in Build, and the settings path has no
    // per-frame CreateBitmap — so any frame-2 provider call is necessarily a re-fetch of a frame-1 identity.
    const auto callsFirst = callsAfterFirst - callsBeforeRouted;
    const auto revisionFirst = revisionAfterFirst - revisionBeforeRouted;
    const auto callsSecond = callsAfterSecond - callsAfterFirst;
    const auto revisionSecond = revisionAfterSecond - revisionAfterFirst;
    // 调用多于修订增量意味着有登记失败（图集满→跳过并挂起帧边界重排）。此时第二帧的重取是设计行为，
    // 但同时意味着页面放不进 2048×2048 的界面图集——这是产品缺口，必须在这里失败，不能静默放行。
    // 私有回退登记只给修订加、不调提供者，所以 revision >= calls 仍成立；该检查在“跳过数 > 私有登记数”
    // 时必然抓到跳过。
    // More calls than revision delta means a registration failed (atlas full -> skip, boundary repack pended).
    // The frame-2 re-fetch is then designed behaviour, but it also means the page does not fit the 2048x2048 UI
    // atlas — a product gap that must fail here instead of passing silently. Private-path fallback registrations
    // only add revision without calling the provider, so revision >= calls still holds; the check catches any
    // skip whenever skips outnumber private registrations.
    std::printf("[IMAGE] %s: frame1 calls=%llu revision=%llu fit=%s, frame2 calls=%llu revision=%llu\n", label,
                (unsigned long long)callsFirst, (unsigned long long)revisionFirst,
                revisionFirst >= callsFirst ? "yes" : "NO",
                (unsigned long long)callsSecond, (unsigned long long)revisionSecond);
    PAGE_EXPECT(revisionFirst >= callsFirst);
    PAGE_EXPECT(callsSecond == 0);
    PAGE_EXPECT(revisionSecond == 0);
    PAGE_EXPECT(frameSame);

    // 核对公共文字命令在菜单页面上重现相同像素。
    // Verify that the public text commands reproduce the same menu pixels.
    cmm::gfx::Surface::SetPublicRouteText(true);
    std::vector<Instance> textInstances;
    std::vector<std::uint8_t> textPixels;
    PAGE_EXPECT(fixture.Render(fixture.third, textInstances, textPixels));
    const auto textStats = cmm::ui::Widgets::SettingListRouteStats();
    ReportCoverage(label, textStats, textInstances.size());
    PAGE_EXPECT(textStats.texts > 0);
    const auto textDiff = ComparePixels(privatePixels, textPixels);
    std::string textWhy;
    const bool textSame = SameInstances(privateInstances, textInstances, textWhy);
    std::printf("[TEXT] %s: text public -> %zu of %zu pixels differ, max channel delta %u, instances %s\n", label,
                textDiff.differing, textDiff.total, textDiff.maxDelta, textSame ? "identical" : "differ");
    if (!textSame) std::printf("[TEXT] %s: first instance difference: %s\n", label, textWhy.c_str());
    PAGE_EXPECT(textDiff.maxDelta <= 1);
    std::printf("[TEXT] %s: verdict %s\n", label, textDiff.maxDelta <= 1 ? "within one pixel step" : "drifts");
    cmm::gfx::Surface::SetPublicRouteText(false);
    std::printf("[PASS] PublicPageRoute %s\n", label);
    return 0;
}

} // namespace

// 设置列表页的公共命令路径验证：实例逐字节相同、像素逐点相同，并报告覆盖与缺口。
// Public command verification of the settings list page: identical instances byte for byte, identical pixels point
// for point, with coverage and gaps reported.
int TestPublicPageRoute() {
    struct RestoreRoutes {
        bool enabled = cmm::gfx::Surface::PublicRouteEnabled();
        bool text = cmm::gfx::Surface::PublicRouteText();
        ~RestoreRoutes() {
            cmm::gfx::Surface::SetPublicRouteEnabled(enabled);
            cmm::gfx::Surface::SetPublicRouteText(text);
        }
    } routes;
    {
        cmm::test::GfxRecord record;
        record.Attach(160, 120);
        if (record.font) {
            auto format = cmm::gfx::CreateTextFormat();
            format->SetTextAlignment(cmm::gfx::TextAlign::Trailing);
            format->SetParagraphAlignment(cmm::gfx::ParagraphAlign::Far);
            format->SetWordWrapping(cmm::gfx::TextWrap::None);
            cmm::gfx::TextLayoutHolder layout(record.surface.CreateTextLayout(L"Aligned", format.get(), 120.f, 80.f));
            cmm::gfx::BrushHolder brush;
            PAGE_EXPECT(layout && record.surface.CreateSolidColorBrush(cmm::gfx::MakeColor(1, 1, 1, 1),
                reinterpret_cast<cmm::gfx::Brush**>(&brush)));
            record.surface.PushLayer(0.5f);
            record.surface.DrawTextLayout({4.f, 4.f}, layout.get(), brush.get());
            const auto reference = record.Instances();
            PAGE_EXPECT(!reference.empty());
            record.Begin();
            record.batch.SetFonts(&record.fonts);
            cmm::gfx::Surface::SetPublicRouteEnabled(true);
            cmm::gfx::Surface::SetPublicRouteText(true);
            cmm::gfx::PublicRouteStats stats{};
            record.surface.BeginPublicRoute(&stats);
            record.surface.DrawTextLayout({4.f, 4.f}, layout.get(), brush.get());
            record.surface.EndPublicRoute();
            record.surface.PopLayer();
            PAGE_EXPECT(stats.texts == 1 && reference.size() == record.Instances().size());
            for (std::size_t i = 0; i < reference.size(); ++i) {
                const auto& routed = record.Instances()[i];
                for (unsigned edge = 0; edge < 4; ++edge)
                    PAGE_EXPECT(cmm::test::Near(routed.bounds[edge], reference[i].bounds[edge]));
                PAGE_EXPECT(cmm::test::Near(routed.color[3], reference[i].color[3], 1.0f / 255.0f));
            }
        }
    }
    // 第一场景：顶部未滚动，行集合完整落在列表视口内。
    // First scenario: scrolled to the top, the row set sits inside the list viewport.
    if (CheckScenario("settings-top", 0.0f) != 0) return 1;
    // 第二场景：滚动后首行被列表裁剪切掉，裁剪状态因此真正参与绘制。
    // Second scenario: after scrolling, the clip cuts the first row, so the clip state really takes part.
    if (CheckScenario("settings-scrolled", 120.0f) != 0) return 1;
    return 0;
}
