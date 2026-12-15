#include "cmm_ui_hud.h"

#include "core/cmm_config.h"
#include "core/cmm_diagnostics.h"
#include "core/cmm_environment.h"
#include "mod_discovery/cmm_registry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

// 本文件：紧凑性能叠加层实现 —— 250 毫秒刷新一次读数，逐帧只用已缓存的字形宽度绘制
// This file: implements the compact performance overlay — readings refresh every 250 milliseconds and each frame only
// draws with the cached glyph advance
//
// [Design] 外观为设计和功能需要：这是宿主自己的诊断读数面板，游戏内没有对应的黑色小面板或等宽字形排版，
// 因此配色只锚定 [GameCSS] cdcommon_font.css:10 .font-text-main 的 #f6f0f0 文字色，黑底与透明度由玩家设置。
// [Design] The look is a design and functional requirement: this is the host's own diagnostic readout, and the game has
// no matching black panel or monospace layout, so only the #f6f0f0 text colour comes from
// [GameCSS] cdcommon_font.css:10 .font-text-main while the black backdrop and its opacity are player settings.

namespace cmm::ui {
namespace {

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

// 绘制缓存：目标、工厂或字号变化时整体重建，其余帧只画不建
// Draw cache: rebuilt as a whole when the target, factory or font size changes, and only used otherwise
struct HudResources {
    ID2D1RenderTarget* target = nullptr;
    IDWriteFactory* dwrite = nullptr;
    IDWriteTextFormat* format = nullptr;
    ID2D1SolidColorBrush* text = nullptr;
    ID2D1SolidColorBrush* label = nullptr;
    ID2D1SolidColorBrush* box = nullptr;
    ID2D1SolidColorBrush* edge = nullptr;
    float fontPx = 0.0f;
    float advance = 0.0f;
    float lineHeight = 0.0f;
    float padding = 0.0f;
    float radius = 0.0f;
    unsigned boxRgb = 0xFFFFFFFFu;
    unsigned boxOpacity = 0xFFFFFFFFu;
};

HudResources g_res;

// 读数缓存：只在刷新周期到达时重建行数据
// Reading cache: rebuilds the row data only when the refresh period elapses
struct HudFrame {
    std::vector<HudRow> rows;
    std::uint64_t lastRefresh = 0;
};

HudFrame g_frame;

// UTF-8 转宽字符串，供 DirectWrite 绘制使用
// Convert UTF-8 to a wide string for DirectWrite
std::wstring Utf8ToWide(const std::string& u8) {
    if (u8.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), static_cast<int>(u8.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, u8.c_str(), static_cast<int>(u8.size()), out.data(), n);
    return out;
}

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

// 计算 10 个等宽字符的推进量，用于逐段定位；等宽字体的单字符宽度恒定
// Measure the advance of ten fixed-width glyphs for run placement; a monospace face has one constant character width
float MeasureAdvance(ID2D1RenderTarget* dc, IDWriteFactory* dwrite, IDWriteTextFormat* format) {
    if (!dc || !dwrite || !format) return 0.0f;
    IDWriteTextLayout* layout = nullptr;
    if (FAILED(dwrite->CreateTextLayout(L"0000000000", 10, format, 4096.0f, 64.0f, &layout)) || !layout) return 0.0f;
    DWRITE_TEXT_METRICS metrics{};
    const HRESULT measured = layout->GetMetrics(&metrics);
    layout->Release();
    if (FAILED(measured) || metrics.width <= 0.0f) return 0.0f;
    return metrics.width / 10.0f;
}

// 释放全部缓存对象，供重建与停止共用
// Release every cached object, shared by rebuilding and shutdown
void ReleaseResources() {
    if (g_res.format) { g_res.format->Release(); g_res.format = nullptr; }
    if (g_res.text) { g_res.text->Release(); g_res.text = nullptr; }
    if (g_res.label) { g_res.label->Release(); g_res.label = nullptr; }
    if (g_res.box) { g_res.box->Release(); g_res.box = nullptr; }
    if (g_res.edge) { g_res.edge->Release(); g_res.edge = nullptr; }
    g_res.target = nullptr;
    g_res.dwrite = nullptr;
    g_res.fontPx = 0.0f;
    g_res.advance = 0.0f;
    g_res.lineHeight = 0.0f;
    g_res.padding = 0.0f;
    g_res.radius = 0.0f;
    g_res.boxRgb = 0xFFFFFFFFu;
    g_res.boxOpacity = 0xFFFFFFFFu;
}

// 准备绘制资源：目标、工厂或字号变化时整体重建
// Prepare draw resources, rebuilding everything when the target, factory or font size changes
bool EnsureResources(ID2D1RenderTarget* dc, IDWriteFactory* dwrite, float screenHeight) {
    if (!dc || !dwrite) return false;
    const float scale = std::clamp(screenHeight / 1080.0f, 1.0f, kMaxFontScale);
    const float fontPx = std::round(kBaseFontPx * scale);
    const bool reusable = g_res.format && g_res.text && g_res.label && g_res.target == dc &&
                          g_res.dwrite == dwrite && g_res.fontPx == fontPx && g_res.advance > 0.0f;
    if (reusable) return true;
    ReleaseResources();

    IDWriteTextFormat* format = nullptr;
    if (FAILED(dwrite->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, fontPx, L"", &format)) ||
        !format) {
        return false;
    }
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    format->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    format->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    const float advance = MeasureAdvance(dc, dwrite, format);
    if (advance <= 0.0f) {
        format->Release();
        return false;
    }
    g_res.format = format;
    g_res.advance = advance;
    g_res.fontPx = fontPx;
    g_res.lineHeight = std::round(fontPx * kLineHeightPerFontPx);
    g_res.padding = std::round(fontPx * kPaddingPerFontPx);
    g_res.radius = std::max(2.0f, std::round(fontPx * kRadiusPerFontPx));
    g_res.target = dc;
    g_res.dwrite = dwrite;
    // 正文白与说明灰：与面板其余文字一致，透明度只作用在底板
    // Body white and caption grey match the rest of the panel, and transparency only affects the backdrop
    dc->CreateSolidColorBrush(D2D1::ColorF(0xF6F0F0), &g_res.text);
    dc->CreateSolidColorBrush(D2D1::ColorF(0x969690), &g_res.label);
    dc->CreateSolidColorBrush(D2D1::ColorF(0xFFFFFF, 0.16f), &g_res.edge);
    return g_res.text && g_res.label && g_res.edge;
}

}  // 结束匿名命名空间。
   // End the anonymous namespace.

bool CompactPerformanceOverlayEnabled() noexcept {
    if (!Diagnostics::Instance().Enabled()) return false;
    return HostConfigStore::Instance().GetCompactOverlaySettings().enabled;
}

void RenderCompactPerformanceOverlay(ID2D1RenderTarget* dc, IDWriteFactory* dwrite, float screenWidth, float screenHeight) {
    if (!dc || !dwrite) return;
    const auto settings = HostConfigStore::Instance().GetCompactOverlaySettings();
    if (!settings.enabled || !Diagnostics::Instance().Enabled()) return;
    if (!EnsureResources(dc, dwrite, screenHeight)) return;

    const std::uint64_t now = GetTickCount64();
    if (g_frame.lastRefresh == 0 || now - g_frame.lastRefresh >= kRefreshIntervalMs) {
        g_frame.lastRefresh = now;
        BuildRows();
        RequestLiveMetricsSample();
    }
    if (g_frame.rows.empty()) return;

    // 底板颜色与透明度变化时重建画刷，其余帧复用
    // The backdrop brush is rebuilt when the colour or opacity changes and reused otherwise
    const unsigned opacity = std::clamp(settings.opacity_percent, 20u, 100u);
    if (!g_res.box || g_res.boxRgb != settings.rgb || g_res.boxOpacity != opacity) {
        if (g_res.box) {
            g_res.box->Release();
            g_res.box = nullptr;
        }
        const float red = static_cast<float>((settings.rgb >> 16) & 0xFFu) / 255.0f;
        const float green = static_cast<float>((settings.rgb >> 8) & 0xFFu) / 255.0f;
        const float blue = static_cast<float>(settings.rgb & 0xFFu) / 255.0f;
        const float alpha = static_cast<float>(opacity) / 100.0f;
        dc->CreateSolidColorBrush(D2D1::ColorF(red, green, blue, alpha), &g_res.box);
        g_res.boxRgb = settings.rgb;
        g_res.boxOpacity = opacity;
        if (!g_res.box) return;
    }

    std::size_t maxChars = 0;
    for (const auto& row : g_frame.rows) {
        std::size_t chars = 0;
        for (const auto& span : row) chars += span.text.size();
        maxChars = std::max(maxChars, chars);
    }
    const float boxWidth = std::round(2.0f * g_res.padding + static_cast<float>(maxChars) * g_res.advance);
    const float boxHeight = std::round(2.0f * g_res.padding +
                                       static_cast<float>(g_frame.rows.size()) * g_res.lineHeight);
    // 四角定位：与屏幕边缘固定留 5 个设备像素，越界时整体回收到屏幕内
    // Corner placement: a fixed 5 device-pixel gap from the screen edge, pulled back inside on overflow
    constexpr float kScreenInset = 5.0f;
    float left = std::clamp(kScreenInset, 0.0f, std::max(0.0f, screenWidth - boxWidth));
    float top = std::clamp(kScreenInset, 0.0f, std::max(0.0f, screenHeight - boxHeight));
    if (settings.corner == 1 || settings.corner == 3) left = std::max(0.0f, screenWidth - boxWidth - kScreenInset);
    if (settings.corner >= 2) top = std::max(0.0f, screenHeight - boxHeight - kScreenInset);

    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    const D2D1_ROUNDED_RECT backdrop =
        D2D1::RoundedRect(D2D1::RectF(left, top, left + boxWidth, top + boxHeight), g_res.radius, g_res.radius);
    dc->FillRoundedRectangle(backdrop, g_res.box);
    dc->DrawRoundedRectangle(backdrop, g_res.edge, 1.0f);

    float y = top + g_res.padding;
    for (const auto& row : g_frame.rows) {
        float x = left + g_res.padding;
        for (const auto& span : row) {
            if (span.text.empty()) continue;
            const auto wide = Utf8ToWide(span.text);
            if (!wide.empty()) {
                const D2D1_RECT_F bounds =
                    D2D1::RectF(x, y, x + static_cast<float>(wide.size()) * g_res.advance + g_res.advance * 2.0f,
                                y + g_res.lineHeight + g_res.fontPx);
                ID2D1SolidColorBrush* brush = span.value ? g_res.text : g_res.label;
                dc->DrawText(wide.c_str(), static_cast<UINT32>(wide.size()), g_res.format, bounds, brush,
                             D2D1_DRAW_TEXT_OPTIONS_NONE, DWRITE_MEASURING_MODE_NATURAL);
            }
            x += static_cast<float>(span.text.size()) * g_res.advance;
        }
        y += g_res.lineHeight;
    }
}

void ReleaseCompactPerformanceOverlayResources() noexcept {
    ReleaseResources();
    g_frame.rows.clear();
    g_frame.lastRefresh = 0;
}

// 结束 cmm::ui 命名空间。
// End the cmm::ui namespace.
}
