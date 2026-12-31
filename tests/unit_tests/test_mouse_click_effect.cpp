#include "overlay/cmm_overlay_input.h"
#include "overlay/ui/cmm_ui_controller.h"
#include "overlay/ui/cmm_ui_widgets.h"
#include "test_gfx_record.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

namespace cmm::ui {
struct NativeClickEffectTestAccess {
    static const MouseClickEffect& Effect(const UiController& controller) { return controller.m_clickEffect; }
};
}

// 覆盖点击事件跨帧传递、移动后定位、重播与清理，以及录制出的圆环实例与渲染状态恢复。
// Cover click transfer across frames, anchoring after movement, restart and cleanup, plus the recorded ring
// instance and render-state restoration.
int TestNativeMouseClickEffect() {
    using namespace cmm;
    using namespace cmm::ui;

#define CLICK_CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Mouse click effect check failed at %d: %s\n", __LINE__, #condition); return 1; } } while (false)

    auto& input = OverlayInput::Instance();
    input.Reset();
    input.SetTextEditing(false, false);
    input.CancelKeybindCapture();
    for (const UINT message : {WM_LBUTTONDOWN, WM_LBUTTONDBLCLK, WM_RBUTTONDOWN, WM_RBUTTONDBLCLK}) {
        input.HandleWin32Message(nullptr, message, 0, MAKELPARAM(64, 64));
        input.HandleWin32Message(nullptr, WM_MOUSEMOVE, 0, MAKELPARAM(220, 160));
        const auto mouse = input.GetMouseStateAndClearEvents();
        CLICK_CHECK(mouse.clickEffect.pending && mouse.clickEffect.x == 64 && mouse.clickEffect.y == 64);
        CLICK_CHECK(mouse.x == 220 && mouse.y == 160);
        CLICK_CHECK(!input.GetMouseStateAndClearEvents().clickEffect.pending);
    }
    input.HandleWin32Message(nullptr, WM_LBUTTONUP, 0, MAKELPARAM(220, 160));
    input.HandleWin32Message(nullptr, WM_KEYDOWN, VK_SPACE, 0);
    CLICK_CHECK(!input.GetMouseStateAndClearEvents().clickEffect.pending);
    input.HandleWin32Message(nullptr, WM_LBUTTONDOWN, 0, MAKELPARAM(64, 64));
    input.HandleWin32Message(nullptr, WM_LBUTTONDOWN, 0, MAKELPARAM(100, 80));
    CLICK_CHECK(input.GetMouseStateAndClearEvents().clickEffect.x == 100);
    input.HandleWin32Message(nullptr, WM_LBUTTONDOWN, 0, MAKELPARAM(64, 64));
    input.HandleWin32Message(nullptr, WM_KILLFOCUS, 0, 0);
    CLICK_CHECK(!input.GetMouseStateAndClearEvents().clickEffect.pending);
    input.HandleWin32Message(nullptr, WM_LBUTTONDOWN, 0, MAKELPARAM(64, 64));
    input.Reset();
    CLICK_CHECK(!input.GetMouseStateAndClearEvents().clickEffect.pending);

    // [GameCSS] clickeffectpanel.html:9,30-35：零时刻可见、350ms 后透明；重新点击从新位置重新开始。
    // [GameCSS] clickeffectpanel.html:9,30-35: visible at time zero, transparent after 350ms; another click restarts at the new position.
    MouseClickEffect effect;
    CLICK_CHECK(effect.Sample(0).opacity == 0);
    effect.Start(64, 64, 0);
    const auto initial = effect.Sample(0);
    const auto middle = effect.Sample(175);
    CLICK_CHECK(std::abs(initial.opacity - .4f) < .00001f && middle.opacity > 0 && middle.opacity < initial.opacity);
    CLICK_CHECK(middle.radius > initial.radius && middle.strokeWidth < initial.strokeWidth);
    CLICK_CHECK(effect.Sample(350).opacity == 0 && effect.Sample(100000).opacity == 0);
    effect.Start(100, 80, 1000);
    CLICK_CHECK(effect.clientX == 100 && effect.clientY == 80 && effect.Sample(1000).opacity == initial.opacity);
    CLICK_CHECK(effect.Sample(999).opacity == initial.opacity);

    // 绘制目标把圆环折算成一条椭圆实例；断言沿用旧像素断言的几何与带宽语义。
    // The drawing target folds the ring into one ellipse instance; the assertions keep the geometry and
    // band-width semantics of the former pixel checks.
    cmm::test::GfxRecord record;
    record.Attach(320, 200);
    auto& surface = record.surface;
    CLICK_CHECK(surface.Ready() && surface.Width() == 320 && surface.Height() == 200);
    UiController controller;
    CLICK_CHECK(controller.Initialize(&surface, GetModuleHandleW(nullptr)));
    controller.NotifyOpened();
    input.Reset();
    input.HandleWin32Message(nullptr, WM_LBUTTONDOWN, 0, MAKELPARAM(64, 64));
    input.HandleWin32Message(nullptr, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(220, 160));
    record.Begin();
    CLICK_CHECK(controller.RenderFrame(&surface, cmm::ui::ComputeViewportMetrics(320, 200), "eng"));
    CLICK_CHECK(record.batch.AcceptedAll());
    const auto captured = NativeClickEffectTestAccess::Effect(controller);
    CLICK_CHECK(captured.active && captured.clientX == 64 && captured.clientY == 64);
    record.Begin();
    CLICK_CHECK(controller.RenderFrame(&surface, cmm::ui::ComputeViewportMetrics(320, 200), "eng"));
    CLICK_CHECK(NativeClickEffectTestAccess::Effect(controller).started == captured.started);
    controller.NotifyClosing();
    controller.NotifyOpened();
    CLICK_CHECK(!NativeClickEffectTestAccess::Effect(controller).active);

    RenderContext ctx;
    ctx.dc = &surface;
    ctx.theme = &controller.GetTheme();
    ctx.clickEffect = &effect;
    ctx.viewport = ComputeViewportMetrics(1920, 1080);
    ctx.mouseValid = true;
    ctx.mouseX = 220;
    ctx.mouseY = 160;
    effect.Start(64, 64, 1000);
    auto* white = ctx.theme->PureWhite();
    CLICK_CHECK(white != nullptr);
    white->SetOpacity(.73f);
    using Instance = rendering::GpuDrawBatch::Instance;
    const auto render = [&](ULONGLONG tick) {
        ctx.frameTick = tick;
        record.Begin();
        surface.SetTransform(rendering::Matrix::Scale(ctx.viewport.scale, ctx.viewport.scale) *
                             rendering::Matrix::Translation(ctx.viewport.originX, ctx.viewport.originY));
        surface.SetAntialiasMode(true);
        surface.Clear({0.0f, 0.0f, 0.0f, 0.0f});
        Widgets::RenderMouseClickEffect(ctx);
        return record.batch.AcceptedAll();
    };
    // 环形覆盖判定：实例记录椭圆半径与描边宽度，带宽即旧像素断言的可见区域。
    // Ring coverage: the instance records the ellipse radius and stroke width, and the band is exactly the
    // visible area the former pixel checks probed.
    const auto ringCovers = [](const Instance& ring, float x, float y) {
        const float centerX = (ring.bounds[0] + ring.bounds[2]) * 0.5f;
        const float centerY = (ring.bounds[1] + ring.bounds[3]) * 0.5f;
        const float radius = (ring.bounds[2] - ring.bounds[0]) * 0.5f;
        const float half = ring.params[1] * 0.5f;
        const float distance = std::sqrt((x - centerX) * (x - centerX) + (y - centerY) * (y - centerY));
        return distance >= radius - half && distance <= radius + half;
    };
    CLICK_CHECK(render(1000));
    CLICK_CHECK(white->GetOpacity() == .73f && surface.GetAntialiasMode());
    const auto firstFrame = record.Instances();
    // [GameCSS] clickeffectpanel.html:8,30：空心圆环应出现在按下点，移动后的指针位置不应产生绘制。
    // [GameCSS] clickeffectpanel.html:8,30: the hollow ring appears at the press point, leaving the moved pointer position untouched.
    CLICK_CHECK(firstFrame.size() == 1);
    const auto& ring = firstFrame.front();
    CLICK_CHECK(ring.params[0] == 1.0f && std::abs(ring.params[1] - effect.Sample(1000).strokeWidth) < .0001f);
    CLICK_CHECK((ring.color[3] * 255.0f) > 90.0f && ring.color[0] == 1.0f && ring.color[1] == 1.0f);
    CLICK_CHECK(ringCovers(ring, 76.0f, 68.0f) && !ringCovers(ring, 68.0f, 68.0f));
    CLICK_CHECK(!ringCovers(ring, 220.0f, 160.0f));
    CLICK_CHECK(render(1175));
    const auto middleFrame = record.Instances();
    CLICK_CHECK(middleFrame.size() == 1);
    // 动画推进：半径扩大、带宽收窄，实例几何必须随之变化。
    // The animation advances: the radius grows and the band narrows, so the recorded geometry must change.
    CLICK_CHECK(middleFrame.front().bounds[2] - middleFrame.front().bounds[0] > ring.bounds[2] - ring.bounds[0]);
    CLICK_CHECK(middleFrame.front().params[1] < ring.params[1]);
    // 中间帧的探针由 cmm_ui_click_effect.h 的 CSS 关键帧表推导，而非拟合实测值：t=0.5 时
    // centerOffset=(0.5-0.175)*12=3.9、radius=(4+2*0.5)*3.3=16.5、strokeWidth=2*3.3=6.6，
    // 环心在 (64+3.9,64+3.9)=(67.9,67.9)，带宽 [13.2,19.8]。空心环在任何时刻都不覆盖自己的圆心
    // （旧探针 67.6,67.6 恰好是 t=0 的环心，距中间帧环心仅 0.42，落在孔内），
    // 所以探针必须取模型推导的带上点：环心再加 radius，即 (84.4,67.9)。
    // The middle-frame probe is derived from the CSS keyframe table in cmm_ui_click_effect.h, not fitted to
    // observed values: at t=0.5 centerOffset=(0.5-0.175)*12=3.9, radius=(4+2*0.5)*3.3=16.5 and
    // strokeWidth=2*3.3=6.6, so the centre is (64+3.9,64+3.9)=(67.9,67.9) with band [13.2,19.8]. A hollow
    // ring never covers its own centre at any time (the old probe 67.6,67.6 is exactly the t=0 centre, only
    // 0.42 from the middle centre — inside the hole), so the probe must be the model-derived band point:
    // centre plus radius, i.e. (84.4,67.9).
    const auto midModel = effect.Sample(1175);
    const float midProbeX = ctx.viewport.ClientToVirtualX(effect.clientX) + midModel.centerOffset + midModel.radius;
    const float midProbeY = ctx.viewport.ClientToVirtualY(effect.clientY) + midModel.centerOffset;
    if (!ringCovers(middleFrame.front(), midProbeX, midProbeY)) {
        // 打印中间帧环的实际几何与模型值，失败时可直接判定是动画曲线变化还是记录几何变化。
        // Print the middle ring's actual geometry against the model values so a failure separates an
        // animation-curve change from a recording-geometry change without a rebuild.
        const auto& r = middleFrame.front();
        const float cx = (r.bounds[0] + r.bounds[2]) * 0.5f, cy = (r.bounds[1] + r.bounds[3]) * 0.5f;
        const float radius = (r.bounds[2] - r.bounds[0]) * 0.5f, half = r.params[1] * 0.5f;
        const float distance = std::sqrt((midProbeX - cx) * (midProbeX - cx) + (midProbeY - cy) * (midProbeY - cy));
        std::printf("[CLICK] middle ring center=%g,%g radius=%g (model %g) half=%g (model %g) probe=%g,%g distance=%g band=[%g,%g]\n",
                    cx, cy, radius, midModel.radius, half, midModel.strokeWidth * 0.5f, midProbeX, midProbeY,
                    distance, radius - half, radius + half);
    }
    CLICK_CHECK(ringCovers(middleFrame.front(), midProbeX, midProbeY));
    // 按下点附近 (68,68) 必须始终留在环孔内：它到中间帧环心 (67.9,67.9) 仅 0.14，远小于孔内缘 13.2；
    // 首帧已对同一点断言过孔内无墨迹（旧 alphaAt(68,68)==0 的记录形式）。
    // The press-point area (68,68) must stay inside the hole: it is only 0.14 from the middle centre
    // (67.9,67.9), far inside the inner edge 13.2; the first frame already asserted no ink at the same point
    // (the recorded form of the former alphaAt(68,68)==0 check).
    CLICK_CHECK(!ringCovers(middleFrame.front(), 68.0f, 68.0f));
    CLICK_CHECK(render(1350) && record.Instances().empty());
    ctx.device = InputDevice::Gamepad;
    CLICK_CHECK(render(1000) && record.Instances().empty());
    ctx.forceShowCursor = true;
    CLICK_CHECK(render(1000));
    CLICK_CHECK(record.Instances().size() == 1 && record.Instances().front().bounds[0] == ring.bounds[0] &&
                record.Instances().front().bounds[1] == ring.bounds[1] &&
                record.Instances().front().color[3] == ring.color[3]);

    // 客户区和渲染分辨率不同时，点击必须经过与光标相同的一次坐标转换，且描边宽度同步按视口缩放。
    // When client and render resolutions differ, clicks must use the same single coordinate conversion as the cursor,
    // and the stroke width must scale with the viewport as well.
    ctx.viewport = ComputeViewportMetrics(3840, 2160, 1920, 1080);
    CLICK_CHECK(render(1000));
    CLICK_CHECK(record.Instances().size() == 1);
    CLICK_CHECK(std::abs(record.Instances().front().params[1] - effect.Sample(1000).strokeWidth * ctx.viewport.scale) < .0001f);
    CLICK_CHECK(ringCovers(record.Instances().front(), 152.0f, 136.0f));
    CLICK_CHECK(!ringCovers(record.Instances().front(), 76.0f, 68.0f));

    // 低分辨率（720p）下描边宽度同样按视口比例缩小，避免显得过粗。
    // At lower resolutions (720p) the stroke width scales down with the viewport so it never looks overly thick.
    ctx.viewport = ComputeViewportMetrics(1280, 720, 1280, 720);
    CLICK_CHECK(render(1000));
    CLICK_CHECK(record.Instances().size() == 1);
    CLICK_CHECK(std::abs(record.Instances().front().params[1] - effect.Sample(1000).strokeWidth * ctx.viewport.scale) < .0001f);
    input.Reset();
    std::printf("[PASS] TestNativeMouseClickEffect\n");
    return 0;
#undef CLICK_CHECK
}
