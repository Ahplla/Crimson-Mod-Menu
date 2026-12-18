#include "cmm_ui_hud.h"
#include "crimson_mod_menu.hpp"

#include "core/cmm_config.h"
#include "core/cmm_diagnostics.h"
#include "core/cmm_environment.h"
#include "mod_discovery/cmm_registry.h"
#include "bridge/cmm_i18n.h"
#include "core/cmm_background_task.h"
#include "overlay/cmm_font_loader.h"
#include "overlay/cmm_system_fonts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

// 本文件：紧凑性能叠加层实现 —— 250 毫秒刷新一次读数，逐帧只用已缓存的字形宽度绘制
// This file: implements the compact performance overlay — readings refresh every 250 milliseconds and each frame only
// draws with the cached text advances
//
// [Design] 外观为设计和功能需要：这是宿主自己的诊断读数面板，游戏内没有对应的黑色小面板或等宽字形排版，
// 因此配色只锚定 [GameCSS] cdcommon_font.css:10 .font-text-main 的 #f6f0f0 文字色，黑底与透明度由玩家设置。
// [Design] The look is a design and functional requirement: this is the host's own diagnostic readout, and the game has
// no matching black panel or monospace layout, so only the #f6f0f0 text colour comes from
// [GameCSS] cdcommon_font.css:10 .font-text-main while the black backdrop and its opacity are player settings.

namespace cmm::ui {
namespace {

struct HudFontCache {
    BackgroundTask<std::shared_ptr<rendering::NativeFont>> pending;
    std::shared_ptr<rendering::NativeFont> font;
    std::string requestedLanguage;
    std::string loadedLanguage;
    std::uint64_t requestedRevision = 0;
    std::uint64_t loadedRevision = 0;
    std::uint64_t nextPoll = 0;
};

thread_local HudFontCache g_font;

// 读数刷新周期：250 毫秒足够稳定，也让逐帧工作只剩绘制
// Reading refresh period: 250 milliseconds is steady enough while leaving only drawing to each frame
constexpr std::uint64_t kRefreshIntervalMs = 250;
// 最多列出的模组层数量，其余并入 mods 合计
// Maximum number of mod layers listed; the rest fold into the mods total
constexpr std::size_t kMaxModRows = 3;
// 层名最大显示字符数，超长模组名不会撑宽面板
// Maximum layer-name characters, so an overlong mod name cannot widen the panel
constexpr std::size_t kMaxLayerNameChars = 16;
// 1080p 下的基准字号与上限字号，高分辨率按视口高度等比放大
// Base font size at 1080p and its cap; higher resolutions scale by viewport height
constexpr float kBaseFontPx = 11.0f;
constexpr float kMaxFontScale = 1.5f;
// 面板圆角与内边距都按字号等比，改字号不会露出直角或挤压文字
// Panel radius and padding scale with the font size, so a larger font never shows square corners or cramped text
constexpr float kRadiusPerFontPx = 3.0f / kBaseFontPx;
constexpr float kPaddingPerFontPx = 6.0f / kBaseFontPx;
constexpr float kLineHeightPerFontPx = 13.0f / kBaseFontPx;

// 一段文本及其配色：value 为真时用正文白，为假时用说明灰
// One text run and its colour: value draws in body white, everything else in caption grey
struct HudSpan {
    std::string text;
    bool value = true;
};

using HudRow = std::vector<HudSpan>;

// [GameCSS] cdcommon_font.css:10 .font-text-main 提供正文色，诊断面板沿用当前游戏语言字体。
// [GameCSS] cdcommon_font.css:10 .font-text-main supplies the text color for the diagnostic readout.
struct HudResources {
    float fontPx{}, lineHeight{}, padding{}, radius{}, textWidth{};
    const rendering::NativeFont* measuredWith = nullptr;
    std::vector<float> advances;
    std::vector<rendering::PositionedGlyph> glyphs;
    crimson::DrawList draw;
};

HudResources g_res;

// 读数缓存：只在刷新周期到达时重建行数据
// Reading cache: rebuilds the row data only when the refresh period elapses
struct HudFrame {
    std::vector<HudRow> rows;
    std::vector<float> fps;
    std::uint64_t lastRefresh = 0;
};

HudFrame g_frame;

// 定点格式化：避免把精度差异留给流格式化的全局状态
// Fixed-point formatting so precision never depends on stream global state
std::string Fixed(double value, int precision) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%.*f", precision, value);
    return buf;
}

// 追加一段正文数值
// Append a body-value run
void AddValue(HudRow& row, std::string text) {
    row.push_back(HudSpan{std::move(text), true});
}

// 追加一段说明文字
// Append a caption run
void AddLabel(HudRow& row, const char* text) {
    if (!text || !*text) return;
    row.push_back(HudSpan{text, false});
}

// 层名裁剪：过长时截断并保留省略号，避免一行被单个模组撑爆
// Trim a layer name, keeping the ellipsis so one mod cannot stretch the whole line
std::string ShortenName(const std::string& name) {
    if (name.size() <= kMaxLayerNameChars) return name;
    std::string out = name.substr(0, kMaxLayerNameChars - 1);
    out += "~";
    return out;
}

// 组装全部读数行：第一行帧率，随后帧时间、叠加层合计、逐层耗时、处理器与显卡、内存与显存
// Compose every reading row: frame rate first, then frame time, overlay totals, per-layer cost, CPU and GPU, memory
void BuildRows() {
    FrameTimingSummary frame{};
    Diagnostics::Instance().SnapshotFrame(&frame);
    if (std::isfinite(frame.average_fps) && frame.average_fps > 0) {
        if (g_frame.fps.size() == 120) g_frame.fps.erase(g_frame.fps.begin());
        g_frame.fps.push_back(static_cast<float>(frame.average_fps));
    }
    std::vector<OverlayLayerTiming> layers;
    Diagnostics::Instance().SnapshotOverlay(&layers);

    // 宿主自己的耗时既单列一行，也参与总计，模组层只作为对照
    // The host's own cost gets its own row and also counts in the total, while mod layers are the reference
    const OverlayLayerTiming* hostLayer = nullptr;
    std::vector<const OverlayLayerTiming*> modLayers;
    double modsTotalMs = 0.0;
    for (const auto& layer : layers) {
        if (layer.mod_id == kHostModId) {
            hostLayer = &layer;
            continue;
        }
        modsTotalMs += layer.last_ms;
        modLayers.push_back(&layer);
    }
    std::stable_sort(modLayers.begin(), modLayers.end(),
                     [](const OverlayLayerTiming* a, const OverlayLayerTiming* b) { return a->last_ms > b->last_ms; });
    const double hostMs = hostLayer ? hostLayer->last_ms : 0.0;
    const double overlayTotalMs = hostMs + modsTotalMs;

    LiveMemoryUsage memory{};
    LiveUsage usage{};
    const bool hasUsage = ReadCachedLiveMetrics(&memory, &usage);

    g_frame.rows.clear();
    g_frame.rows.reserve(5 + std::min(modLayers.size(), kMaxModRows));

    // 帧率与窗口内的极值：数字一律用正文白，只有标签是说明灰
    // Frame rate with the window extremes: every digit stays body white and only labels are caption grey
    {
        HudRow row;
        AddLabel(row, "FPS ");
        AddValue(row, Fixed(frame.average_fps, 0));
        AddLabel(row, "  min ");
        AddValue(row, Fixed(frame.minimum_fps, 0));
        AddLabel(row, "  max ");
        AddValue(row, Fixed(frame.maximum_fps, 0));
        g_frame.rows.push_back(std::move(row));
    }
    // 帧时间：平均值与窗口内最长帧分开，避免把最长值当成当前帧时间
    // Frame time: the average and the window's worst frame stay apart so the worst is never mistaken for the current one
    {
        HudRow row;
        AddLabel(row, "frame ");
        AddValue(row, Fixed(frame.average_ms, 2));
        AddLabel(row, " ms  worst ");
        AddValue(row, Fixed(frame.maximum_ms, 2));
        g_frame.rows.push_back(std::move(row));
    }
    // 叠加层合计：只报总量与模组部分，宿主自己的明细留给下一行，避免同一个数字出现两次
    // Overlay totals: the total and the mod share only, leaving the host detail to the next row so no number repeats
    {
        HudRow row;
        AddLabel(row, "overlay ");
        AddValue(row, Fixed(overlayTotalMs, 2));
        AddLabel(row, " ms  mods ");
        AddValue(row, Fixed(modsTotalMs, 2));
        g_frame.rows.push_back(std::move(row));
    }
    // 宿主自己的菜单界面固定占一行并用完整名称：模组层再快也要和它比较才有意义
    // The host menu UI always gets a row under its full name: mod layers only mean something next to it
    {
        HudRow row;
        AddLabel(row, "  Crimson Mod Menu ");
        AddValue(row, Fixed(hostMs, 2));
        AddLabel(row, "  p95 ");
        AddValue(row, Fixed(hostLayer ? hostLayer->p95_ms : 0.0, 2));
        g_frame.rows.push_back(std::move(row));
    }
    for (std::size_t i = 0; i < modLayers.size() && i < kMaxModRows; ++i) {
        HudRow row;
        AddLabel(row, "  ");
        AddValue(row, ShortenName(modLayers[i]->mod_id));
        AddLabel(row, " ");
        AddValue(row, Fixed(modLayers[i]->last_ms, 2));
        AddLabel(row, "  p95 ");
        AddValue(row, Fixed(modLayers[i]->p95_ms, 2));
        g_frame.rows.push_back(std::move(row));
    }
    // 处理器与显卡：整机占用在前，游戏进程自己的占用在后，用 & 连接已用与总量
    // CPU and GPU: machine-wide shares first, the game process after them, joining used and total with an ampersand
    {
        HudRow row;
        AddLabel(row, "CPU ");
        AddValue(row, usage.cpu_available ? Fixed(usage.cpu_percent, 0) : std::string("--"));
        AddLabel(row, "  GPU ");
        AddValue(row, usage.gpu_available ? Fixed(usage.gpu_percent, 0) : std::string("--"));
        AddLabel(row, "  game ");
        const std::string gameCpu = usage.process_cpu_available ? Fixed(usage.process_cpu_percent, 0) : std::string("--");
        const std::string gameGpu = usage.process_gpu_available ? Fixed(usage.process_gpu_percent, 0) : std::string("--");
        AddValue(row, gameCpu + " & " + gameGpu);
        g_frame.rows.push_back(std::move(row));
    }
    // 内存与显存：整机已用 & 总量
    // Memory and VRAM: machine-wide used and total
    {
        HudRow row;
        AddLabel(row, "RAM ");
        AddValue(row, hasUsage ? Fixed(static_cast<double>(memory.ram_used_mib) / 1024.0, 1) + " & " +
                                     Fixed(static_cast<double>(memory.ram_total_mib) / 1024.0, 1) + " GiB"
                               : std::string("--"));
        AddLabel(row, "  VRAM ");
        AddValue(row, hasUsage ? Fixed(static_cast<double>(memory.vram_used_mib) / 1024.0, 1) + " & " +
                                     Fixed(static_cast<double>(memory.vram_total_mib) / 1024.0, 1) + " GiB"
                               : std::string("--"));
        g_frame.rows.push_back(std::move(row));
    }
    // 游戏进程自己的内存与显存：只报已用，总量属于整机
    // The game process's own memory and VRAM report used only, since the totals belong to the machine
    {
        HudRow row;
        AddLabel(row, "game RAM ");
        AddValue(row, hasUsage ? Fixed(static_cast<double>(memory.process_ram_used_mib) / 1024.0, 1) + " GiB"
                               : std::string("--"));
        AddLabel(row, "  VRAM ");
        AddValue(row, hasUsage ? Fixed(static_cast<double>(memory.process_vram_used_mib) / 1024.0, 1) + " GiB"
                               : std::string("--"));
        g_frame.rows.push_back(std::move(row));
    }
}

}  // 结束匿名命名空间。
   // End the anonymous namespace.

rendering::NativeFont* GetCompactHudFont() {
    const auto now = GetTickCount64();
    const auto language = I18nManager::Instance().GetActiveLanguage();
    if (g_font.pending && g_font.pending->Status() != BackgroundStatus::Pending) {
        if (const auto* result = g_font.pending->Get(); result && *result) {
            g_font.font = *result;
            g_font.loadedLanguage = g_font.requestedLanguage;
            g_font.loadedRevision = g_font.requestedRevision;
        } else {
            g_font.nextPoll = now + 1000;
        }
        g_font.pending.reset();
    }
    auto current = [&]() { return g_font.loadedLanguage == language ? g_font.font.get() : nullptr; };
    if (now < g_font.nextPoll || g_font.pending) return current();
    g_font.nextPoll = now + kRefreshIntervalMs;

    auto& loader = FontLoader::Instance();
    if (!loader.IsReady()) return current();
    const auto revision = loader.GameFontRevision();
    if (current() && revision == g_font.loadedRevision) return current();

    // 先等归档索引就绪，再在后台解析当前语言的字体。只有游戏字体不可用才查已安装字体。
    // Wait for the game catalog, then parse the current-language font in the background. Look up installed fonts only if no game font is usable.
    auto task = SubmitBackgroundTask<std::shared_ptr<rendering::NativeFont>>(
        BackgroundLane::GameFont, BackgroundApartment::Mta, [language] {
            auto& loader = FontLoader::Instance();
            for (const auto& bytes : loader.GetGameFontSources(language)) {
                if (auto native = rendering::NativeFont::Open(*bytes))
                    return std::shared_ptr<rendering::NativeFont>(std::move(native));
            }
            if (auto native = OpenInstalledFont(loader.GetFallbackFontFamily(language)))
                return std::shared_ptr<rendering::NativeFont>(std::move(native));
            if (auto native = OpenInstalledFont(L"Segoe UI"))
                return std::shared_ptr<rendering::NativeFont>(std::move(native));
            return std::shared_ptr<rendering::NativeFont>(OpenInstalledFont({}));
        });
    if (task) {
        g_font.requestedLanguage = language;
        g_font.requestedRevision = revision;
        g_font.pending = std::move(task);
    }
    return current();
}

bool CompactPerformanceOverlayEnabled() noexcept {
    if (!Diagnostics::Instance().Enabled()) return false;
    return HostConfigStore::Instance().GetCompactOverlaySettings().enabled;
}

void RenderCompactPerformanceOverlay(const CrimsonModMenuApiV1& api, float screenWidth, float screenHeight,
                                     rendering::NativeFont* measurementFont) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return;
    const auto settings = HostConfigStore::Instance().GetCompactOverlaySettings();
    if (!settings.enabled || !Diagnostics::Instance().Enabled()) return;
    // [GameCSS] cdcommon_font.css:10 .font-text-main 的文字色不随面板透明度变化。
    // [GameCSS] cdcommon_font.css:10 .font-text-main keeps its color independent of panel opacity.
    const float fontPx = std::round(kBaseFontPx * std::clamp(screenHeight / 1080.f, 1.f, kMaxFontScale));
    if (!measurementFont) measurementFont = GetCompactHudFont();
    if (!measurementFont) return;
    bool remeasure = measurementFont != g_res.measuredWith || fontPx != g_res.fontPx;
    if (fontPx != g_res.fontPx) {
        g_res.fontPx = fontPx;
        g_res.lineHeight = std::round(fontPx * kLineHeightPerFontPx);
        g_res.padding = std::round(fontPx * kPaddingPerFontPx);
        g_res.radius = std::max(2.f, std::round(fontPx * kRadiusPerFontPx));
    }

    const std::uint64_t now = GetTickCount64();
    if (g_frame.lastRefresh == 0 || now - g_frame.lastRefresh >= kRefreshIntervalMs) {
        g_frame.lastRefresh = now;
        BuildRows();
        RequestLiveMetricsSample();
        remeasure = true;
    }
    if (g_frame.rows.empty()) return;

    // [GameCSS] cdcommon_font.css:10 .font-text-main 使用当前语言字体。按实际字宽定位同一行的不同颜色。
    // [GameCSS] cdcommon_font.css:10 .font-text-main uses the language font. Position colored spans by their measured width.
    if (remeasure) {
        g_res.measuredWith = measurementFont;
        g_res.advances.clear();
        g_res.textWidth = 0.f;
        for (const auto& row : g_frame.rows) {
            float rowWidth = 0.f;
            for (const auto& span : row) {
                float advance = fontPx * .6f * static_cast<float>(span.text.size());
                if (measurementFont && measurementFont->ShapeLine(span.text, fontPx, g_res.glyphs)) {
                    advance = 0.f;
                    for (const auto& glyph : g_res.glyphs) advance += glyph.advance;
                }
                advance = (std::max)(0.f, advance);
                rowWidth += advance;
                g_res.advances.push_back(advance);
            }
            g_res.textWidth = (std::max)(g_res.textWidth, rowWidth);
        }
    }
    const float boxWidth = std::round(2.f * g_res.padding + g_res.textWidth);
    const float boxHeight = std::round(2.0f * g_res.padding +
                                       static_cast<float>(g_frame.rows.size() + 2) * g_res.lineHeight);
    // 四角定位：与屏幕边缘固定留 5 个设备像素，越界时整体回收到屏幕内
    // Corner placement: a fixed 5 device-pixel gap from the screen edge, pulled back inside on overflow
    constexpr float kScreenInset = 5.0f;
    float left = std::clamp(kScreenInset, 0.0f, std::max(0.0f, screenWidth - boxWidth));
    float top = std::clamp(kScreenInset, 0.0f, std::max(0.0f, screenHeight - boxHeight));
    if (settings.corner == 1 || settings.corner == 3) left = std::max(0.0f, screenWidth - boxWidth - kScreenInset);
    if (settings.corner >= 2) top = std::max(0.0f, screenHeight - boxHeight - kScreenInset);

    auto& draw = g_res.draw;
    draw.Clear();
    const CrimsonColorRGBA panelColor{uint8_t(settings.rgb >> 16), uint8_t(settings.rgb >> 8), uint8_t(settings.rgb),
        uint8_t((std::clamp(settings.opacity_percent, 20u, 100u) * 255u + 50u) / 100u)};
    const crimson::Point panelStart{left, top}, panelEnd{left + boxWidth, top + boxHeight};
    draw.Rect(panelStart, panelEnd, {panelColor}, g_res.radius);
    draw.Rect(panelStart, panelEnd, {{255, 255, 255, 41}, 1.f}, g_res.radius);

    // [GameCSS] cdcommon_font.css:10 .font-text-main 的字体由宿主统一选择。
    // [GameCSS] cdcommon_font.css:10 .font-text-main lets the host select the font for all text commands.
    const CrimsonColorRGBA white{246, 240, 240, 255}, grey{150, 150, 144, 255};
    // 宿主自建的参数块必须填写 struct_size 首字段，否则宿主按旧版探测会把它当成旧布局读错 font_size。
    // Host-built parameter blocks must fill the struct_size first field, or the host's legacy probe misreads
    // them as the old layout and reads font_size from the wrong offset.
    const CrimsonDrawTextParams value{sizeof(CrimsonDrawTextParams), fontPx, &white, 0, 0, 0, nullptr};
    const CrimsonDrawTextParams label{sizeof(CrimsonDrawTextParams), fontPx, &grey, 0, 0, 0, nullptr};
    float y = top + g_res.padding;
    size_t advanceIndex = 0;
    for (const auto& row : g_frame.rows) {
        float x = left + g_res.padding;
        for (const auto& span : row) {
            const float advance = g_res.advances[advanceIndex++];
            if (span.text.empty()) continue;
            draw.Text({x, y}, {x + advance + fontPx, y + g_res.lineHeight + fontPx},
                      span.text.c_str(), span.value ? &value : &label);
            x += advance;
        }
        y += g_res.lineHeight;
    }
    // [GameCSS] cdcommon_font.css:10 .font-text-main 锚定读数，白色帧率折线是用户要求的诊断扩展。
    // [GameCSS] cdcommon_font.css:10 .font-text-main anchors the readout. The white FPS trace is a requested diagnostic addition.
    if (g_frame.fps.size() >= 2) {
        const auto [lo, hi] = std::minmax_element(g_frame.fps.begin(), g_frame.fps.end());
        const float range = std::max(1.f, *hi - *lo);
        const float center = (*hi + *lo) * .5f;
        const float step = (boxWidth - 2 * g_res.padding) / 119.f;
        const auto heightAt = [&](float fps) { return y + g_res.lineHeight * (1.f - 1.8f * (fps - center) / range); };
        for (size_t i = 1; i < g_frame.fps.size(); ++i) {
            const float x = left + boxWidth - g_res.padding - step * static_cast<float>(g_frame.fps.size() - i - 1);
            draw.Line({x - step, heightAt(g_frame.fps[i-1])}, {x, heightAt(g_frame.fps[i])},
                      {{255,255,255,255}, 1.f});
        }
    }
    draw.Flush(api);
}

void ReleaseCompactPerformanceOverlayResources() noexcept {
    g_res = {};
    g_font = {};
    g_frame.rows.clear();
    g_frame.fps.clear();
    g_frame.lastRefresh = 0;
}

// 结束 cmm::ui 命名空间。
// End the cmm::ui namespace.
}
