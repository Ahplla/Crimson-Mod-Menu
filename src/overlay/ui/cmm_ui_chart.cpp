// 图表行绘制：网格、序列、当前值、图例与纵轴范围标签，统一使用 UiTheme 的颜色与字体
// Chart row rendering: grid, series, current values, legend and vertical range labels, using UiTheme colors and fonts throughout
#include "cmm_ui_chart.h"
#include "../../bridge/cmm_i18n.h"

#include <algorithm>
#include <cmath>

namespace cmm::ui {

namespace {

// [GameCSS] cdcommon_font.css:12 #ffd292；templatecommon.css:594,596-597 的交易蓝、独特物品橙、经营绿。
// [GameCSS] cdcommon_font.css:12 #ffd292; templatecommon.css:594,596-597 trade blue, unique-item orange and management green.
// 这是用户授权的扩展图表调色板；模组可显式覆盖序列颜色。
// This is the authorized extension chart palette; mods may explicitly override series colors.
gfx::Color SeriesColor(const RenderContext&, const ChartSeriesSnapshot& series, std::size_t index) {
    if (series.color.a) return gfx::MakeColor(series.color.r / 255.0f, series.color.g / 255.0f, series.color.b / 255.0f, series.color.a / 255.0f);
    constexpr UINT32 palette[]{0xffd292,0x528b9b,0xe29f60,0x6ca885};
    return gfx::MakeColor(palette[index % CRIMSON_CHART_MAX_SERIES]);
}

// [GameCSS] settingsview.css:64 的标题边距和 cdcommon_font.css:28,34 的字体沿用主题；绘图区与网格是扩展设计。
// [GameCSS] Title insets from settingsview.css:64 and fonts from cdcommon_font.css:28,34 reuse the theme; plots and grids are extension design.
// 以下线宽、点径、柱宽、填充透明度、图例间距和坐标留白仅用于扩展图表，不宣称是原生图表参数。
// Stroke and dot sizes, bar widths, fill opacity, legend spacing and axis margins below belong to the extension, not a native chart.
void DrawClippedText(const RenderContext& ctx, const std::wstring& text, gfx::TextFormat* format,
                     const gfx::Rect& bounds, gfx::Brush* brush) {
    if (bounds.right<=bounds.left || bounds.bottom<=bounds.top) return;
    ctx.dc->PushAxisAlignedClip(bounds);
    ctx.theme->DrawTextShadowed(ctx.dc,text,format,bounds,brush);
    ctx.dc->PopAxisAlignedClip();
}

gfx::Color WithAlpha(gfx::Color color, float alpha) {
    color.a *= alpha;
    return color;
}

// 序列最后一个有限值；全部为缺口时返回 NaN。
// The series' last finite value; NaN when every sample is a gap.
double LastFinite(const std::vector<float>& values) {
    for (auto it = values.rbegin(); it != values.rend(); ++it)
        if (std::isfinite(*it)) return *it;
    return std::numeric_limits<double>::quiet_NaN();
}

void DrawRightAligned(const RenderContext& ctx, const std::wstring& text, gfx::TextFormat* format,
                      float right, float top, float bottom, gfx::Brush* brush, float maxWidth = 110) {
    const float width = std::min(maxWidth,ctx.theme->MeasureTextWidth(text, format) + 4.0f);
    DrawClippedText(ctx,text,format,gfx::MakeRect(right-width,top,right,bottom),brush);
}

struct PlotMapping {
    gfx::Rect plot{};
    ChartRange range;
    float Y(double value) const {
        const double t = (value - range.lo) / (range.hi - range.lo);
        const double y = plot.bottom - t * (plot.bottom - plot.top);
        // 夹紧到绘图区附近，避免超大值产生 D2D 无法处理的坐标；超出部分由裁剪隐藏。
        // Clamp near the plot so huge values never produce coordinates D2D cannot handle; clipping hides the excess.
        return static_cast<float>(std::clamp(y, static_cast<double>(plot.top) - 64.0, static_cast<double>(plot.bottom) + 64.0));
    }
};

void DrawSeries(const RenderContext& ctx, const PlotMapping& map,
                const ChartSnapshot& chart, std::size_t index, gfx::Color color) {
    const auto& series = chart.series[index];
    const auto& values = series.values;
    const std::size_t count = values.size();
    if (!count) return;
    const float plotW = map.plot.right - map.plot.left;
    const std::uint32_t capacity = std::max<std::uint32_t>(1u, series.capacity);
    const double base = std::clamp(0.0, map.range.lo, map.range.hi);
    const float baseY = map.Y(base);
    if (chart.kind == CRIMSON_CHART_BARS) {
        // 柱状图按容量等分槽位，最新值位于最右侧；多条序列在同一槽位内并排。
        // Bars split the width into capacity slots with the newest at the right; multiple series sit side by side in a slot.
        const float slot = plotW / static_cast<float>(capacity);
        const float group = slot * 0.72f;
        const float barW = std::max(1.0f, group / static_cast<float>(chart.series.size()));
        auto* brush = ctx.theme->BrushByColor(WithAlpha(color, 0.85f));
        for (std::size_t j = 0; j < count; ++j) {
            if (!std::isfinite(values[j])) continue;
            const float slotLeft = map.plot.right - static_cast<float>(count - j) * slot;
            const float x0 = slotLeft + (slot - group) * 0.5f + static_cast<float>(index) * barW;
            const float y = map.Y(values[j]);
            ctx.dc->FillRectangle(gfx::MakeRect(x0, std::min(y, baseY), x0 + std::max(1.0f, barW - 1.0f), std::max(y, baseY)), brush);
        }
        return;
    }
    const float step = capacity > 1 ? plotW / static_cast<float>(capacity - 1) : 0.0f;
    const auto x = [&](std::size_t j) { return map.plot.right - static_cast<float>(count - 1 - j) * step; };
    const bool filled = chart.kind == CRIMSON_CHART_AREA;
    // 每段连续的有限值构成一条折线；缺口断开折线，孤立点单独绘制圆点。
    // Each run of finite values forms one polyline; gaps break the line and isolated points are drawn as dots.
    // 绘制目标没有路径图元：折线逐段用 DrawLine，面积用竖条带铺满基线与取值之间，圆点用 FillEllipse。
    // The drawing target has no path primitive: the polyline uses one DrawLine per segment, the area fill uses
    // vertical strips between the value and the baseline, and the dots use FillEllipse.
    const auto forEachRun = [&](auto&& run) {
        for (std::size_t j = 0; j < count;) {
            if (!std::isfinite(values[j])) { ++j; continue; }
            std::size_t end = j;
            while (end < count && std::isfinite(values[end])) ++end;
            run(j, end);
            j = end;
        }
    };
    if (filled) {
        // 每个采样段再切 4 列，条带顶端跟随插值后的取值，得到与折线贴合的平滑坡面。
        // Each sample segment is split into four columns whose tops follow the interpolated value, keeping the
        // band flush with the polyline.
        constexpr int kStripColumns = 4;
        auto* brush = ctx.theme->BrushByColor(WithAlpha(color, 0.20f));
        forEachRun([&](std::size_t begin, std::size_t end) {
            for (std::size_t k = begin; k + 1 < end; ++k) {
                const float x0 = x(k), x1 = x(k + 1);
                for (int s = 0; s < kStripColumns; ++s) {
                    const float t0 = static_cast<float>(s) / static_cast<float>(kStripColumns);
                    const float t1 = static_cast<float>(s + 1) / static_cast<float>(kStripColumns);
                    const double middle = values[k] + (values[k + 1] - values[k]) * ((t0 + t1) * 0.5);
                    const float y = map.Y(middle);
                    const float left = x0 + (x1 - x0) * t0, right = x0 + (x1 - x0) * t1;
                    if (right <= left) continue;
                    ctx.dc->FillRectangle(gfx::MakeRect(left, std::min(y, baseY), right, std::max(y, baseY)), brush);
                }
            }
        });
    }
    std::vector<gfx::Point> dots;
    forEachRun([&](std::size_t begin, std::size_t end) {
        if (end - begin == 1) {
            dots.push_back(gfx::MakePoint(x(begin), map.Y(values[begin])));
            return;
        }
        for (std::size_t k = begin; k + 1 < end; ++k)
            ctx.dc->DrawLine(gfx::MakePoint(x(k), map.Y(values[k])),
                             gfx::MakePoint(x(k + 1), map.Y(values[k + 1])),
                             ctx.theme->BrushByColor(color), 2.0f);
    });
    for (const auto& dot : dots) ctx.dc->FillEllipse(gfx::MakeEllipse(dot, 2.0f, 2.0f), ctx.theme->BrushByColor(color));
    // 当前值以实心圆点标出。
    // Mark the current value with a filled dot.
    if (std::isfinite(values.back()))
        ctx.dc->FillEllipse(gfx::MakeEllipse(gfx::MakePoint(x(count - 1), map.Y(values.back())), 3.5f, 3.5f), ctx.theme->BrushByColor(color));
}

} // 匿名命名空间结束
// End of anonymous namespace

void RenderChartRow(const RenderContext& ctx, const DisplayRow& row) {
    if (!row.chart || !ctx.theme || !ctx.dc) return;
    // 渲染线程复用快照缓冲，避免每帧重新分配。
    // The render thread reuses its snapshot buffers to avoid per-frame allocations.
    thread_local ChartSnapshot chart;
    row.chart->Snapshot(chart);
    if (chart.series.empty()) return;

    // [GameCSS] settingsview.css:64 .setting-button-item-name 的内边距用于整行；独立分图是诊断扩展。
    // [GameCSS] settingsview.css:64 .setting-button-item-name insets apply to the row. Independent plots extend diagnostics.
    const auto& b = row.bounds;
    if ((chart.flags & CRIMSON_CHART_SPLIT_SERIES) && chart.series.size() > 1) {
        const float inset = RowIconLayout::kInset;
        const float column = (b.right - b.left - 2 * inset) / static_cast<float>(chart.series.size());
        const auto& theme = *ctx.theme;
        if (column < 16) return;
        ChartSnapshot panel;
        panel.kind = chart.kind;
        panel.flags = chart.flags;
        panel.value_format = chart.value_format;
        panel.y_min = chart.y_min;
        panel.y_max = chart.y_max;
        panel.series.resize(1);
        for (size_t i = 0; i < chart.series.size(); ++i) {
            auto& series = chart.series[i];
            const auto color = SeriesColor(ctx, series, i);
            const float x = b.left + inset + column * static_cast<float>(i);
            const float right = x + column - 8;
            const auto last = LastFinite(series.values);
            const auto value = Utf8ToWide(FormatChartValue(last, chart.value_format));
            const auto label = Utf8ToWide(series.label.empty() ? row.title_utf8 : series.label);
            const float line = 22;
            const bool tall = b.bottom - b.top >= Layout::kRowHeight * 2;
            const float top = b.top + (tall ? 8.f : 0.f);
            ctx.dc->PushAxisAlignedClip({x, b.top, right, b.bottom});
            DrawClippedText(ctx, label, theme.FormatChartCaption(),
                {x, top, tall ? right : x + column * .55f, top + line}, theme.White());
            if (tall) DrawClippedText(ctx, value, theme.FormatChartCaption(),
                {x, top + line, right, top + 2*line}, theme.BrushByColor(color));
            else DrawRightAligned(ctx, value, theme.FormatChartCaption(), right, top, top + line, theme.BrushByColor(color));
            std::swap(panel.series.front(), series);
            PlotMapping plot;
            plot.range = ComputeChartRange(panel);
            plot.plot = {x + 2, top + (tall ? 2*line : line) + 2, right - 2, b.bottom - (tall ? 12.f : 4.f)};
            // [GameCSS] cdcommon_font.css:28,34 的小号文字用于各列独立范围与缺失值提示。
            // [GameCSS] cdcommon_font.css:28,34 small text labels each independent range and empty state.
            if (!std::isfinite(last)) {
                DrawClippedText(ctx, Utf8ToWide(I18nManager::Instance().GetText("cmm_chart_no_data", "No data")),
                                theme.FormatChartCaption(), plot.plot, theme.TextDim());
            } else if (plot.range.valid && plot.plot.bottom > plot.plot.top) {
                if (tall) {
                    const auto high = Utf8ToWide(FormatChartValue(plot.range.hi, chart.value_format));
                    const auto low = Utf8ToWide(FormatChartValue(plot.range.lo, chart.value_format));
                    const float labelWidth = std::min(column * .48f, 6.f + std::max(
                        theme.MeasureTextWidth(high, theme.FormatChartCaption()),
                        theme.MeasureTextWidth(low, theme.FormatChartCaption())));
                    plot.plot.right -= labelWidth;
                    DrawRightAligned(ctx, high, theme.FormatChartCaption(), right, plot.plot.top - 8,
                                     plot.plot.top + 12, theme.TextDim(), labelWidth);
                    DrawRightAligned(ctx, low, theme.FormatChartCaption(), right, plot.plot.bottom - 12,
                                     plot.plot.bottom + 8, theme.TextDim(), labelWidth);
                }
                ctx.dc->PushAxisAlignedClip(plot.plot);
                for (int tick = 0; tick <= 2; ++tick) {
                    const float y = plot.plot.top + (plot.plot.bottom - plot.plot.top) * float(tick) * .5f;
                    ctx.dc->DrawLine({plot.plot.left,y}, {plot.plot.right,y}, theme.BrushByColor(gfx::MakeColor(1,1,1,.12f)));
                }
                DrawSeries(ctx, plot, panel, 0, color);
                ctx.dc->PopAxisAlignedClip();
            }
            std::swap(panel.series.front(), series);
            ctx.dc->PopAxisAlignedClip();
        }
        return;
    }
    const float height = b.bottom - b.top;
    // 单行图表为紧凑的迷你走势图：标题在左，图形占据右侧控件列。
    // A one-row chart is a compact sparkline: the title on the left, the plot in the right control column.
    const bool compact = height < Layout::kRowHeight * 2.0f;
    const std::wstring title = Utf8ToWide(row.title_utf8);
    const auto& theme = *ctx.theme;
    const bool multi = chart.series.size() > 1;

    PlotMapping map;
    map.range = ComputeChartRange(chart);
    bool hasData = false;
    for (const auto& series : chart.series) hasData = hasData || std::isfinite(LastFinite(series.values));

    const float inset = RowIconLayout::kInset;
    const std::wstring primaryValue = Utf8ToWide(FormatChartValue(LastFinite(chart.series[0].values), chart.value_format));
    if (compact) {
        const float valueW = 110.0f;
        map.plot = gfx::MakeRect(b.right - Layout::kControlColW + 16.0f, b.top + 10.0f, b.right - inset - valueW, b.bottom - 10.0f);
        DrawClippedText(ctx, title, theme.FormatItem(), gfx::MakeRect(b.left + inset, b.top, map.plot.left - 16.0f, b.bottom), theme.White());
        DrawRightAligned(ctx, primaryValue, theme.FormatTable(), b.right - inset, b.top, b.bottom,
                         hasData ? static_cast<gfx::Brush*>(theme.Gold()) : static_cast<gfx::Brush*>(theme.TextDim()));
    } else {
        const float headerTop = b.top + 8.0f, headerBottom = b.top + 40.0f;
        const float labelW = 78.0f;
        map.plot = gfx::MakeRect(b.left + inset, headerBottom + (multi ? 30.0f : 14.0f), b.right - inset - labelW, b.bottom - 14.0f);
        DrawClippedText(ctx, title, theme.FormatTable(), gfx::MakeRect(b.left + inset, headerTop, b.right - inset - (multi ? 0.0f : 130.0f), headerBottom), theme.White());
        if (!multi) {
            DrawRightAligned(ctx, primaryValue, theme.FormatTable(), b.right - inset, headerTop, headerBottom,
                             hasData ? static_cast<gfx::Brush*>(theme.Gold()) : static_cast<gfx::Brush*>(theme.TextDim()));
        } else {
            // 扩展图例单独占一行并等分列宽，长标签在单元格内裁剪，避免覆盖标题或其他序列。
            // The extension legend has its own row of equal columns; long labels clip inside cells without covering the title or other series.
            const float slot=(b.right-b.left-2*inset)/static_cast<float>(chart.series.size());
            for (std::size_t i=0;i<chart.series.size();++i) {
                const auto& series=chart.series[i];
                const float x=b.left+inset+static_cast<float>(i)*slot;
                const auto label=Utf8ToWide(series.label);
                const auto value=Utf8ToWide(FormatChartValue(LastFinite(series.values),chart.value_format));
                const float y=headerBottom;
                ctx.dc->FillRectangle({x,y+6,x+8,y+14},theme.BrushByColor(SeriesColor(ctx,series,i)));
                DrawClippedText(ctx,label+(label.empty() ? L"" : L"  ")+value,theme.FormatChartCaption(),
                    {x+14,y,x+slot-10,y+22},theme.White());
            }
        }
    }
    if (map.plot.right - map.plot.left < 8.0f || map.plot.bottom - map.plot.top < 8.0f) return;

    // 细网格：上、中、下等分线，零线与底轴略亮。
    // Subtle grid: evenly spaced lines with the zero line and bottom axis slightly brighter.
    const int divisions = compact ? 1 : 3;
    for (int i = 0; i <= divisions; ++i) {
        const float y = std::floor(map.plot.top + (map.plot.bottom - map.plot.top) * static_cast<float>(i) / divisions) + 0.5f;
        const float alpha = i == divisions ? 0.20f : 0.07f;
        ctx.dc->DrawLine(gfx::MakePoint(map.plot.left, y), gfx::MakePoint(map.plot.right, y), theme.BrushByColor(gfx::MakeColor(1, 1, 1, alpha)), 1.0f);
    }
    if (map.range.valid && map.range.lo < 0 && map.range.hi > 0) {
        const float y = std::floor(map.Y(0.0)) + 0.5f;
        ctx.dc->DrawLine(gfx::MakePoint(map.plot.left, y), gfx::MakePoint(map.plot.right, y), theme.BrushByColor(gfx::MakeColor(1, 1, 1, 0.14f)), 1.0f);
    }

    if (!hasData || !map.range.valid) {
        const std::wstring empty = Utf8ToWide(I18nManager::Instance().GetText("cmm_chart_no_data", "No data"));
        const float w = theme.MeasureTextWidth(empty, theme.FormatSmall()) + 4.0f;
        const float cx = (map.plot.left + map.plot.right) * 0.5f;
        DrawClippedText(ctx, empty, theme.FormatSmall(), gfx::MakeRect(cx - w * 0.5f, map.plot.top, cx + w * 0.5f + 2.0f, map.plot.bottom), theme.TextDim());
        return;
    }

    if (!compact) {
        // 纵轴最大值与最小值标签位于绘图区右侧。
        // Vertical maximum and minimum labels sit right of the plot.
        const float labelRight = b.right - inset;
        DrawRightAligned(ctx, Utf8ToWide(FormatChartValue(map.range.hi, chart.value_format)), theme.FormatSmall(), labelRight,
                         map.plot.top - 10.0f, map.plot.top + 12.0f, theme.TextDim());
        DrawRightAligned(ctx, Utf8ToWide(FormatChartValue(map.range.lo, chart.value_format)), theme.FormatSmall(), labelRight,
                         map.plot.bottom - 12.0f, map.plot.bottom + 10.0f, theme.TextDim());
    }

    ctx.dc->PushAxisAlignedClip(gfx::MakeRect(map.plot.left - 4.0f, map.plot.top - 4.0f, map.plot.right + 4.0f, map.plot.bottom + 1.0f));
    // 柱状与折线/面积共用同一套图元，绘制目标不再需要通过路径几何能力做前置判定。
    // Bars, polylines and areas share the same primitives, so the target needs no path-geometry capability gate.
    for (std::size_t i = 0; i < chart.series.size(); ++i)
        DrawSeries(ctx, map, chart, i, SeriesColor(ctx, chart.series[i], i));
    ctx.dc->PopAxisAlignedClip();
}

} // 命名空间结束
// End of namespace cmm::ui
