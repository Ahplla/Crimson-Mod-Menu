#include "cmm_ui_controls.h"

#include <algorithm>
#include <cmath>

// 本文件：共享控件几何布局与原生主题调色板导出实现 —— 消除原生设置行与自绘嵌入式控件的重复布局代码
// This file: implements shared control geometry layout and native theme palette export — eliminating duplicate layout math between native rows and embedded custom-page controls.

namespace cmm::ui {

void LayoutRowControlBounds(DisplayRow& row, std::uint32_t drawFlags, float labelRatio) {
    const gfx::Rect& full = row.bounds;
    const float w = full.right - full.left;
    const float h = full.bottom - full.top;
    if (w <= 0.0f || h <= 0.0f) {
        row.controlBounds = {0, 0, 0, 0};
        row.leftArrowBounds = {0, 0, 0, 0};
        row.rightArrowBounds = {0, 0, 0, 0};
        row.inlineBtnBounds = {0, 0, 0, 0};
        row.upArrowBounds = {0, 0, 0, 0};
        row.downArrowBounds = {0, 0, 0, 0};
        row.toggleBounds = {0, 0, 0, 0};
        row.sliderTrackBounds = {0, 0, 0, 0};
        return;
    }

    // [GameCSS] settingsview.css:46-47：标准行右侧控件区宽度为 400px；仅控件模式铺满矩形，窄矩形或显式比例按比例缩放。
    // [GameCSS] settingsview.css:46-47: standard rows use a 400px right control column; control-only mode fills the rect, and narrow rects or explicit ratios scale proportionally.
    float ctrlLeft = full.right - Layout::kControlColW;
    if ((drawFlags & CRIMSON_CONTROL_DRAW_CONTROL_ONLY) != 0u) {
        ctrlLeft = full.left;
    } else if (labelRatio > 0.0f) {
        const float clamped = std::clamp(labelRatio, 0.10f, 0.85f);
        ctrlLeft = std::floor(full.left + w * clamped);
    } else if (w < Layout::kControlColW + 120.0f) {
        ctrlLeft = std::floor(full.left + w * 0.45f);
    }
    const float ctrlRight = full.right;
    const float ctrlW = std::max(1.0f, ctrlRight - ctrlLeft);
    row.controlBounds = gfx::MakeRect(ctrlLeft, full.top, ctrlRight, full.bottom);

    const float arrowMargin = std::min(Layout::kArrowMargin, ctrlW * 0.12f);
    const float arrowTop = std::floor(full.top + (h - Layout::kArrowH) * 0.5f);
    row.leftArrowBounds = gfx::MakeRect(ctrlLeft + arrowMargin, arrowTop,
                                        ctrlLeft + arrowMargin + Layout::kArrowW, arrowTop + Layout::kArrowH);
    row.rightArrowBounds = gfx::MakeRect(ctrlRight - arrowMargin - Layout::kArrowW, arrowTop,
                                         ctrlRight - arrowMargin, arrowTop + Layout::kArrowH);

    if (row.kind == RowKind::Button) {
        const float btnInset = (ctrlW >= 260.0f) ? 20.0f : 8.0f;
        const float btnW = std::min(180.0f, std::max(60.0f, ctrlW - btnInset * 2.0f));
        row.inlineBtnBounds = gfx::MakeRect(ctrlRight - btnInset - btnW, full.top + 9.0f,
                                            ctrlRight - btnInset, full.bottom - 9.0f);
    } else {
        row.inlineBtnBounds = {0, 0, 0, 0};
    }

    if (row.kind == RowKind::ReorderItem) {
        // [GameCSS] settingsview.css:39-41 使用原生 24x33 左右箭头布局排序区域，右侧保留开关与分页点点击区
        // [GameCSS] settingsview.css:39-41 use native 24x33 left/right arrows for ordering, with the toggle area on the right
        row.upArrowBounds = gfx::MakeRect(ctrlLeft + arrowMargin, arrowTop,
                                          ctrlLeft + arrowMargin + Layout::kArrowW, arrowTop + Layout::kArrowH);
        row.downArrowBounds = gfx::MakeRect(ctrlLeft + std::min(150.0f, ctrlW * 0.375f), arrowTop,
                                            ctrlLeft + std::min(150.0f, ctrlW * 0.375f) + Layout::kArrowW, arrowTop + Layout::kArrowH);
        row.toggleBounds = gfx::MakeRect(ctrlLeft + std::min(210.0f, ctrlW * 0.525f), full.top + 4.0f,
                                         ctrlRight - 20.0f, full.bottom - 4.0f);
    } else {
        row.upArrowBounds = {0, 0, 0, 0};
        row.downArrowBounds = {0, 0, 0, 0};
        row.toggleBounds = {0, 0, 0, 0};
    }

    if (row.kind == RowKind::Slider || row.kind == RowKind::ColorChannel || row.kind == RowKind::RangeSlider) {
        constexpr float kTrackHitH = 22.0f;
        // [GameCSS] selection.css:10,18,44 #ReflectSliderSlideContainer：普通及区间滑块共用 150px 轨道与数值前 10px 间距。
        // [GameCSS] selection.css:10,18,44 #ReflectSliderSlideContainer: single and range sliders share the 150px track and 10px value gap.
        const float trackLeft = (ctrlW >= Layout::kControlColW - 1.0f)
            ? std::floor(ctrlLeft + 88.0f)
            : std::floor(row.leftArrowBounds.right + 16.0f);
        const float trackW = std::min(Layout::kGaugeWidth, std::max(40.0f, row.rightArrowBounds.left - trackLeft - 76.0f));
        const float trackRight = trackLeft + trackW;
        const float trackTop = full.top + (h - kTrackHitH) * 0.5f;
        row.sliderTrackBounds = gfx::MakeRect(trackLeft, trackTop, trackRight, trackTop + kTrackHitH);
    } else {
        row.sliderTrackBounds = {0, 0, 0, 0};
    }
}

namespace {
CrimsonColorRGBA ToRgba(const gfx::Color& c) noexcept {
    auto clampByte = [](float v) -> uint8_t {
        const int iv = static_cast<int>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f));
        return static_cast<uint8_t>(std::clamp(iv, 0, 255));
    };
    return {clampByte(c.r), clampByte(c.g), clampByte(c.b), clampByte(c.a)};
}
} // namespace

void FillThemePalette(const UiTheme& theme, CrimsonThemePalette& out) {
    // [GameCSS] cdcommon_font.css & cdcommon.css：直接从当前主题画刷提取原生色值，保证与菜单一致。
    // [GameCSS] cdcommon_font.css & cdcommon.css: extract native colors directly from the active theme brushes for consistency.
    auto brushColor = [](gfx::Brush* b, gfx::Color fallback) -> CrimsonColorRGBA {
        return ToRgba(b ? b->GetColor() : fallback);
    };
    out.white = brushColor(theme.White(), gfx::MakeColor(246.0f / 255.0f, 240.0f / 255.0f, 240.0f / 255.0f, 1.0f));
    out.gold = brushColor(theme.Gold(), gfx::MakeColor(249.0f / 255.0f, 213.0f / 255.0f, 152.0f / 255.0f, 1.0f));
    out.yellow = brushColor(theme.Yellow(), gfx::MakeColor(249.0f / 255.0f, 213.0f / 255.0f, 152.0f / 255.0f, 1.0f));
    out.text_dim = brushColor(theme.TextDim(), gfx::MakeColor(172.0f / 255.0f, 172.0f / 255.0f, 172.0f / 255.0f, 1.0f));
    out.disabled = brushColor(theme.Disabled(), gfx::MakeColor(81.0f / 255.0f, 81.0f / 255.0f, 81.0f / 255.0f, 1.0f));
    out.panel_bg = {0x17, 0x17, 0x17, 204};
    out.row_hover = {0xf1, 0xe9, 0xda, 26};
    out.gauge_fill = brushColor(theme.GaugeFill(), gfx::MakeColor(0xf3 / 255.0f, 0xf0 / 255.0f, 0xe1 / 255.0f, 1.0f));
    out.gauge_back = brushColor(theme.GaugeBack(), gfx::MakeColor(0x10 / 255.0f, 0x10 / 255.0f, 0x10 / 255.0f, 1.0f));
    out.gauge_border = brushColor(theme.GaugeBorder(), gfx::MakeColor(0x6c / 255.0f, 0x6c / 255.0f, 0x6c / 255.0f, 1.0f));
    out.status_ok = {0x31, 0xba, 0x7e, 255};
    out.status_warning = {0xf9, 0xd5, 0x98, 255};
    out.status_error = {0xd1, 0x4d, 0x45, 255};
}

} // namespace cmm::ui
