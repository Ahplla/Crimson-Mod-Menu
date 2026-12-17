#include "cmm_overlay_renderer.h"
#include "cmm_font_loader.h"
#include "cmm_font_stack.h"
#include "cmm_system_fonts.h"
#include "../bridge/cmm_i18n.h"
#include "cmm_overlay_text.h"

#include <algorithm>
#include <string>

// 本文件：OverlayRenderer 门面实现 —— 全部转发给 ui::UiController，并实现内部文字渲染服务
// This file: implements the OverlayRenderer facade — forwards to ui::UiController and implements internal text rendering services.

namespace cmm {

// 返回全局单例
// Return the global singleton
OverlayRenderer& OverlayRenderer::Instance() {
    static auto* s_instance = new OverlayRenderer;
    return *s_instance;
}

// 初始化内部控制器
// Initialize the internal controller
bool OverlayRenderer::Initialize(HMODULE selfModule) {
    return m_controller.Initialize(nullptr, selfModule);
}

// 释放内部控制器资源
// Release the internal controller resources
void OverlayRenderer::Release() {
    m_controller.Release();
}

// 渲染一帧并透传返回值（false 表示请求关闭菜单）
// Render one frame and pass through the result (false requests closing the menu)
bool OverlayRenderer::RenderFrame(gfx::Surface* dc, float screenWidth, float screenHeight,
                                  const std::string& currentLanguage) {
    return m_controller.RenderFrame(dc, screenWidth, screenHeight, currentLanguage);
}

// 内部服务：通过扩展参数在叠加层上绘制宽字符文本（支持自定义字号、颜色、原生阴影开关、对齐方式与字体族）
// Internal service: draw wide-character text via extended parameters (supports size, color, shadow toggle, alignment, and font family)
int DrawTextWideEx(
    void* surface,
    const wchar_t* text_wide,
    float x,
    float y,
    float width,
    float height,
    const CrimsonDrawTextParams* params) {
    if (!surface || !text_wide || text_wide[0] == L'\0' || width <= 0.0f || height <= 0.0f) return 0;
    auto* dc = static_cast<gfx::Surface*>(surface);
    if (!dc->Ready()) return 0;

    // 字体族留空时由绘制目标按菜单同一套顺序选字：游戏当前语言字体优先，系统字体兜底。
    // An empty family lets the drawing target apply the menu order: game fonts for the current language first, system fonts last.
    rendering::FontStack custom;
    if (params && params->custom_font_family && params->custom_font_family[0] != L'\0') {
        if (auto face = OpenInstalledFont(params->custom_font_family))
            custom.Add(std::shared_ptr<rendering::NativeFont>(std::move(face)));
    }

    gfx::TextFormatHolder format = gfx::CreateTextFormat();
    format->SetFontSize((params && params->font_size > 0.0f) ? params->font_size : 18.0f);
    gfx::TextAlign align = gfx::TextAlign::Leading;
    if (params) {
        if (params->text_alignment == 1) align = gfx::TextAlign::Center;
        else if (params->text_alignment == 2) align = gfx::TextAlign::Trailing;
    }
    format->SetTextAlignment(align);
    gfx::ParagraphAlign valign = gfx::ParagraphAlign::Center;
    if (params) {
        if (params->paragraph_alignment == 0) valign = gfx::ParagraphAlign::Near;
        else if (params->paragraph_alignment == 2) valign = gfx::ParagraphAlign::Far;
    }
    format->SetParagraphAlignment(valign);
    format->SetWordWrapping(gfx::TextWrap::Wrap);
    if (custom.Size() > 0) format->SetFonts(&custom);

    gfx::TextLayoutHolder layout(dc->CreateTextLayout(std::wstring_view(text_wide), format.get(), width, height));
    if (!layout) return 0;

    const CrimsonColorRGBA* color = params ? params->color : nullptr;
    const gfx::Color fgColor = color
        ? gfx::MakeColor(color->r / 255.0f, color->g / 255.0f, color->b / 255.0f, color->a / 255.0f)
        : gfx::MakeColor(1.0f, 1.0f, 1.0f, 1.0f);
    gfx::BrushHolder fgBrush;
    if (!dc->CreateSolidColorBrush(fgColor, reinterpret_cast<gfx::Brush**>(&fgBrush))) return 0;

    // [GameCSS] cdcommon_font.css text-shadow: 2px 2px 1px #181818 阴影由绘制目标按同一偏移生成
    // [GameCSS] cdcommon_font.css text-shadow: 2px 2px 1px #181818 the target emits the same offset
    const int decoration = (params ? params->shadowed : 1) ? 1 : 0;
    dc->DrawTextLayout(gfx::MakePoint(x, y), layout.get(), fgBrush.get(), decoration);
    return 1;
}

// 内部服务：在叠加层上使用游戏原生字体绘制宽字符文本（可选带 2px #181818 原生阴影）
// Internal service: draw wide-character text using the game's native font (optionally with 2px #181818 native shadow)
int DrawTextWide(
    void* d2d1_render_target,
    const wchar_t* text_wide,
    float x,
    float y,
    float width,
    float height,
    float font_size,
    const CrimsonColorRGBA* color,
    int shadowed) {
    CrimsonDrawTextParams p{};
    p.font_size = font_size;
    p.color = color;
    p.shadowed = shadowed;
    p.text_alignment = 0;
    p.paragraph_alignment = 1;
    return DrawTextWideEx(d2d1_render_target, text_wide, x, y, width, height, &p);
}

// 内部服务：通过扩展参数在叠加层上绘制 UTF-8 文本（支持自定义字号、颜色、原生阴影开关、对齐方式与字体族）
// Internal service: draw UTF-8 text via extended parameters (supports size, color, shadow toggle, alignment, and font family)
int DrawTextUtf8Ex(
    void* d2d1_render_target,
    const char* text_utf8,
    float x,
    float y,
    float width,
    float height,
    const CrimsonDrawTextParams* params) {
    if (!text_utf8 || text_utf8[0] == '\0') return 0;
    int len = MultiByteToWideChar(CP_UTF8, 0, text_utf8, -1, nullptr, 0);
    if (len <= 1) return 0;
    std::wstring ws(static_cast<std::size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text_utf8, -1, ws.data(), len);
    return DrawTextWideEx(d2d1_render_target, ws.c_str(), x, y, width, height, params);
}

// 内部服务：在叠加层上使用游戏原生字体绘制 UTF-8 文本（可选带 2px #181818 原生阴影）
// Internal service: draw UTF-8 text using the game's native font (optionally with 2px #181818 native shadow)
int DrawTextUtf8(
    void* d2d1_render_target,
    const char* text_utf8,
    float x,
    float y,
    float width,
    float height,
    float font_size,
    const CrimsonColorRGBA* color,
    int shadowed) {
    CrimsonDrawTextParams p{};
    p.font_size = font_size;
    p.color = color;
    p.shadowed = shadowed;
    p.text_alignment = 0;
    p.paragraph_alignment = 1;
    return DrawTextUtf8Ex(d2d1_render_target, text_utf8, x, y, width, height, &p);
}

// 内部服务：精确度量文字。参数推导与绘制一致，且不依赖绘制目标，因此可在回调之外调用。
// Internal service: measure text exactly. The parameter derivation matches drawing and no drawing target is
// required, so it is callable outside a callback.
int MeasureTextWideEx(const wchar_t* text_wide, const CrimsonDrawTextParams* params, float max_width,
                      float max_height, CrimsonTextMetrics* out) {
    if (!out) return 0;
    // 按调用方给出的 struct_size 决定可写字段，旧版更短的结构体只写宽度。
    // The caller's struct_size decides which fields may be written; an older shorter struct only takes the width.
    const uint32_t size = out->struct_size ? out->struct_size : static_cast<uint32_t>(sizeof(*out));
    if (size >= offsetof(CrimsonTextMetrics, width) + sizeof(out->width)) out->width = 0.0f;
    if (size >= offsetof(CrimsonTextMetrics, height) + sizeof(out->height)) out->height = 0.0f;
    if (size >= offsetof(CrimsonTextMetrics, line_count) + sizeof(out->line_count)) out->line_count = 0;
    if (!text_wide || text_wide[0] == L'\0') return 0;

    rendering::FontStack custom;
    if (params && params->custom_font_family && params->custom_font_family[0] != L'\0') {
        if (auto face = OpenInstalledFont(params->custom_font_family))
            custom.Add(std::shared_ptr<rendering::NativeFont>(std::move(face)));
    }
    gfx::TextFormatHolder format = gfx::CreateTextFormat();
    if (!format) return 0;
    format->SetFontSize((params && params->font_size > 0.0f) ? params->font_size : 18.0f);
    gfx::TextAlign align = gfx::TextAlign::Leading;
    if (params) {
        if (params->text_alignment == 1) align = gfx::TextAlign::Center;
        else if (params->text_alignment == 2) align = gfx::TextAlign::Trailing;
    }
    format->SetTextAlignment(align);
    gfx::ParagraphAlign valign = gfx::ParagraphAlign::Center;
    if (params) {
        if (params->paragraph_alignment == 0) valign = gfx::ParagraphAlign::Near;
        else if (params->paragraph_alignment == 2) valign = gfx::ParagraphAlign::Far;
    }
    format->SetParagraphAlignment(valign);
    format->SetWordWrapping(gfx::TextWrap::Wrap);
    // 绘制时字体栈由绘制目标提供；度量没有目标，因此显式取当前语言的菜单字体栈。
    // A drawing target supplies the stack while drawing; measuring has none, so take the menu stack explicitly.
    if (custom.Size() > 0) {
        format->SetFonts(&custom);
    } else {
        format->SetFonts(FontStackCache::Instance().Get(I18nManager::Instance().GetActiveLanguage()));
    }
    if (!format->Fonts() || !format->Fonts()->Size()) return 0;

    // 临时绘制目标只负责排版，不绑定批次，因此度量与是否有绘制目标无关。
    // The scratch target only lays text out and binds no batch, so measuring never needs a drawing target.
    gfx::Surface scratch;
    gfx::TextLayoutHolder layout(scratch.CreateTextLayout(std::wstring_view(text_wide), format.get(),
                                                          max_width, max_height));
    if (!layout) return 0;
    const auto& metrics = layout->GetMetrics();
    out->width = metrics.widthIncludingTrailingWhitespace;
    out->height = metrics.height;
    out->line_count = metrics.lineCount;
    return 1;
}

// 内部服务：UTF-8 文本度量，转成宽字符后走同一套排版。
// Internal service: UTF-8 measurement; the string is widened and shares the same layout path.
int MeasureTextUtf8Ex(const char* text_utf8, const CrimsonDrawTextParams* params, float max_width, float max_height,
                      CrimsonTextMetrics* out) {
    if (!text_utf8 || text_utf8[0] == '\0') return 0;
    const int len = MultiByteToWideChar(CP_UTF8, 0, text_utf8, -1, nullptr, 0);
    if (len <= 1) return 0;
    std::wstring wide(static_cast<std::size_t>(len - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text_utf8, -1, wide.data(), len);
    return MeasureTextWideEx(wide.c_str(), params, max_width, max_height, out);
}

// 文字渲染服务命名空间结束。
// End of the text rendering service namespace.
}
