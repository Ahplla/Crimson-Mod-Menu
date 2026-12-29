#pragma once

#include "cmm_native_text.h"
#include "cmm_types.h"

#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

// 本文件：TextLayout 多行排版声明 —— HarfBuzz 逐段整形、SheenBidi 双向排序、FreeType 度量，
// 覆盖换行、对齐、行距、度量与命中测试，替代 DirectWrite 的 gfx::TextLayoutView。
// This file: declares TextLayout, multi-line layout on HarfBuzz shaping, SheenBidi ordering and
// FreeType metrics, covering wrapping, alignment, line spacing, metrics and hit testing in place of
// DirectWrite's gfx::TextLayoutView.

namespace cmm::rendering {

// 行内水平对齐；对应 DWRITE_TEXT_ALIGNMENT。
// Horizontal alignment inside the layout box; mirrors DWRITE_TEXT_ALIGNMENT.
enum class TextAlign { Leading, Center, Trailing };

// 整块垂直对齐；对应 DWRITE_PARAGRAPH_ALIGNMENT。
// Vertical alignment of the whole block; mirrors DWRITE_PARAGRAPH_ALIGNMENT.
enum class ParagraphAlign { Near, Center, Far };

// 换行策略；EmergencyBreak 允许在任意字形之间断开，等价于 gfx::TextWrap::EmergencyBreak。
// Wrapping policy; EmergencyBreak allows a break between any two glyphs, like gfx::TextWrap::EmergencyBreak.
enum class TextWrap { None, Wrap, EmergencyBreak };

struct TextStyle {
    float size = 18.0f;
    // 0 表示使用字体自然行高；否则为统一行高。
    // 0 uses the face's natural line height, otherwise a uniform line height.
    float lineHeight = 0.0f;
    // 0 表示按行高自动居中基线；否则为行顶到基线的距离。
    // 0 centers the baseline in the line box, otherwise the distance from the line top to the baseline.
    float baseline = 0.0f;
    TextAlign align = TextAlign::Leading;
    ParagraphAlign paragraph = ParagraphAlign::Near;
    TextWrap wrap = TextWrap::Wrap;
};

// 按优先次序排列的字体栈；逐字回退到第一个具备该字形的字体。
// Fonts in priority order; each character falls back to the first font that provides its glyph.
class FontStack {
public:
    void Clear();
    bool Add(std::shared_ptr<NativeFont> font);
    std::size_t Size() const noexcept { return fonts_.size(); }
    bool SameFaces(const FontStack& other) const noexcept { return fonts_ == other.fonts_; }
    NativeFont* Font(std::size_t index) const noexcept {
        return index < fonts_.size() ? fonts_[index].get() : nullptr;
    }
    // 字体集合变化计数；字形缓存据此失效。
    // Revision counter for the font set; glyph caches key off it.
    std::uint64_t Revision() const noexcept { return revision_; }
    // 返回字体下标与字形下标；无字体具备该字形时返回 false。
    // Resolve the font index and glyph index, or false when no font provides the glyph.
    bool Resolve(std::uint32_t codepoint, unsigned& fontIndex, std::uint32_t& glyphIndex) const;

private:
    std::vector<std::shared_ptr<NativeFont>> fonts_;
    std::uint64_t revision_ = 1;
};

// 已排好的字形；坐标以行起点为原点，y 为字形顶到行顶的距离。
// A positioned glyph; coordinates are relative to the line origin and y is the glyph top within the line.
struct GlyphPlacement {
    unsigned font = 0;
    std::uint32_t index = 0;
    std::uint32_t position = 0;
    float x = 0.0f;
    float y = 0.0f;
    float advance = 0.0f;
};

// 行内簇起点，用于命中测试与光标定位。
// A cluster origin inside a line, used for hit testing and caret placement.
struct TextCluster {
    std::uint32_t position = 0;
    float x = 0.0f;
};

struct LayoutLine {
    std::vector<GlyphPlacement> glyphs;
    std::vector<TextCluster> clusters;
    float x = 0.0f;
    float top = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float baseline = 0.0f;
    std::uint32_t start = 0;
    std::uint32_t length = 0;
    std::uint32_t trailing = 0;
    std::uint32_t newline = 0;
};

struct LayoutMetrics {
    float left = 0.0f;
    float top = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float widthIncludingTrailingWhitespace = 0.0f;
    float layoutWidth = 0.0f;
    float layoutHeight = 0.0f;
    std::uint32_t lineCount = 0;
};

struct LayoutLineMetrics {
    std::uint32_t length = 0;
    std::uint32_t trailing = 0;
    std::uint32_t newline = 0;
    float height = 0.0f;
    float baseline = 0.0f;
};

struct TextHit {
    std::uint32_t position = 0;
    std::uint32_t length = 0;
    bool trailing = false;
    bool inside = false;
};

// 排版结果。UTF-16 码元偏移与 DirectWrite 的度量接口保持一致，调用方无需换算。
// A laid-out text. Offsets are UTF-16 code units to match the DirectWrite metrics callers already use.
struct CachedTextLayout {
    std::vector<LayoutLine> lines;
    LayoutMetrics metrics{};
};

class TextLayout {
public:
    bool Build(const FontStack& fonts, std::wstring_view text, const TextStyle& style,
               float maxWidth, float maxHeight);
    void Clear();

    bool Valid() const noexcept { return cached_ && !cached_->lines.empty(); }
    // 排版使用的字号（像素）；渲染端按该字号栅格化字形。
    // Pixel size the layout was built with; renderers rasterize glyphs at it.
    float Size() const noexcept { return size_; }
    const std::vector<LayoutLine>& Lines() const noexcept;
    const LayoutMetrics& Metrics() const noexcept;

    bool LineMetrics(std::size_t index, LayoutLineMetrics& out) const;
    bool HitTestPoint(float x, float y, TextHit& out) const;
    // 指定文本范围覆盖的矩形，可能跨多行；坐标为布局坐标。
    // Rectangles covered by a text range, possibly spanning lines, in layout coordinates.
    bool HitTestRange(std::uint32_t start, std::uint32_t length, std::vector<Rect>& out) const;

    // 排版缓存统计与清理（供单元测试与诊断查询）。
    // Layout cache statistics and reset (for unit tests and diagnostics).
    struct CacheStats {
        std::uint64_t hits = 0;
        std::uint64_t misses = 0;
        std::size_t entries = 0;
    };
    static CacheStats GetCacheStats();
    static void ClearCache();

private:
    std::shared_ptr<const CachedTextLayout> cached_;
    float maxWidth_ = 0.0f;
    float size_ = 0.0f;
};

} // namespace cmm::rendering
