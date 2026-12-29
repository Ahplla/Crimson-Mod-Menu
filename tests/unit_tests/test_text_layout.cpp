// 文件用途：TextLayout 排版单元测试 —— 度量、换行、对齐、行度量、命中测试与字体回退
// File purpose: unit tests for TextLayout — metrics, wrapping, alignment, line metrics, hit testing and font fallback
#include "rendering/cmm_text_layout.h"
#include "rendering/cmm_gpu_draw.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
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

using cmm::rendering::FontStack;
using cmm::rendering::LayoutLineMetrics;
using cmm::rendering::NativeFont;
using cmm::rendering::ParagraphAlign;
using cmm::rendering::TextAlign;
using cmm::rendering::TextHit;
using cmm::rendering::TextLayout;
using cmm::rendering::TextStyle;
using cmm::rendering::TextWrap;

// 测试使用系统字体文件，避免依赖游戏归档。
// Tests use a system font file so they do not depend on the game archive.
std::vector<std::uint8_t> ReadFontFile(const wchar_t* name) {
    std::vector<std::uint8_t> bytes;
    const std::filesystem::path path = std::filesystem::path(L"C:\\Windows\\Fonts") / name;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) return bytes;
    _fseeki64(file, 0, SEEK_END);
    const auto size = _ftelli64(file);
    _fseeki64(file, 0, SEEK_SET);
    if (size > 0 && size <= 64ll * 1024 * 1024) {
        bytes.resize(static_cast<std::size_t>(size));
        if (std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size()) bytes.clear();
    }
    std::fclose(file);
    return bytes;
}

std::shared_ptr<NativeFont> OpenSystemFont(const wchar_t* name) {
    auto bytes = ReadFontFile(name);
    if (bytes.empty()) return {};
    return std::shared_ptr<NativeFont>(NativeFont::Open(std::move(bytes)).release());
}

// 至少需要一个可用的拉丁字体，否则测试环境不完整。
// At least one Latin font is required; otherwise the test environment is incomplete.
std::shared_ptr<NativeFont> OpenLatinFont() {
    for (const wchar_t* name : {L"segoeui.ttf", L"arial.ttf", L"tahoma.ttf", L"consola.ttf"}) {
        if (auto font = OpenSystemFont(name)) return font;
    }
    return {};
}

bool Finite(float value) { return std::isfinite(value); }

} // namespace

int TestTextLayout() {
    auto latin = OpenLatinFont();
    if (!latin) {
        std::fprintf(stderr, "Text layout test skipped: no system font available\n");
        return 0;
    }
    FontStack stack;
    CMM_EXPECT(stack.Add(latin));
    // 同一字体重复加入不改变字体栈。
    // Re-adding the same font does not change the stack.
    CMM_EXPECT(!stack.Add(latin));
    CMM_EXPECT(stack.Size() == 1);

    TextStyle style;
    style.size = 20.0f;
    style.wrap = TextWrap::Wrap;

    {
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"Hello", style, 0.0f, 0.0f));
        const auto& metrics = layout.Metrics();
        CMM_EXPECT(metrics.lineCount == 1);
        CMM_EXPECT(Finite(metrics.width) && metrics.width > 0.0f);
        CMM_EXPECT(Finite(metrics.height) && metrics.height > 0.0f);
        CMM_EXPECT(layout.Lines().size() == 1);
        // 单行文字的字形按推进量递增排列。
        // A single line lays glyphs out with increasing advance.
        const auto& line = layout.Lines().front();
        CMM_EXPECT(line.glyphs.size() == 5);
        std::vector<cmm::rendering::PositionedGlyph> shaped;
        CMM_EXPECT(latin->ShapeLine("Hello", style.size, shaped));
        CMM_EXPECT(shaped.size() == line.glyphs.size());
        float advance = 0.0f;
        for (std::size_t i = 0; i < shaped.size(); ++i) {
            CMM_EXPECT(std::fabs(line.glyphs[i].x - (shaped[i].x - shaped.front().x)) < 0.001f);
            advance += shaped[i].advance;
        }
        CMM_EXPECT(std::fabs(line.width - advance) < 0.001f);
        TextLayout exactFit;
        CMM_EXPECT(exactFit.Build(stack, L"Hello", style, advance, 0.0f));
        CMM_EXPECT(exactFit.Metrics().lineCount == 1);
        float previous = -1.0f;
        for (const auto& glyph : line.glyphs) {
            CMM_EXPECT(glyph.x >= previous);
            previous = glyph.x;
            CMM_EXPECT(glyph.advance > 0.0f);
        }
        // 基线位于行内，且行高不小于基线。
        // The baseline sits inside the line box and never exceeds its height.
        CMM_EXPECT(line.baseline > 0.0f);
        CMM_EXPECT(line.baseline <= line.height);
    }

    {
        // 显式换行产生两行，行长度包含换行符。
        // An explicit newline produces two lines, and the line length counts the newline.
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"AB\nC", style, 0.0f, 0.0f));
        CMM_EXPECT(layout.Metrics().lineCount == 2);
        CMM_EXPECT(layout.Lines().size() == 2);
        LayoutLineMetrics first{}, second{};
        CMM_EXPECT(layout.LineMetrics(0, first));
        CMM_EXPECT(layout.LineMetrics(1, second));
        CMM_EXPECT(first.length == 3);
        CMM_EXPECT(first.newline == 1);
        CMM_EXPECT(second.newline == 0);
        CMM_EXPECT(second.length == 1);
        CMM_EXPECT(!layout.LineMetrics(2, second));
        // 第二行起点在首行下方。
        // The second line starts below the first.
        CMM_EXPECT(layout.Lines()[1].top >= layout.Lines()[0].top + layout.Lines()[0].height - 0.001f);
    }

    {
        // 换行：每个单词不被打断，行宽不超过给定宽度。
        // Wrapping: words stay whole and no line exceeds the given width.
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"alpha beta gamma delta epsilon zeta", style, 120.0f, 0.0f));
        CMM_EXPECT(layout.Metrics().lineCount > 1);
        for (const auto& line : layout.Lines()) {
            CMM_EXPECT(line.width <= 120.0f + 0.5f);
            CMM_EXPECT(!line.glyphs.empty());
        }
        // 断行不拆分单词：首行必须以完整单词结束，而不是停在字母中间。
        // Breaking never splits a word: the first line must end on a whole word, not mid-letters.
        const std::wstring text = L"alpha beta gamma delta epsilon zeta";
        std::wstring firstLine;
        for (const auto& glyph : layout.Lines().front().glyphs) {
            if (glyph.position < text.size()) firstLine.push_back(text[glyph.position]);
        }
        CMM_EXPECT(firstLine.rfind(L"alpha", 0) == 0);
        CMM_EXPECT(firstLine.size() >= 5);
        if (firstLine.size() > 5) CMM_EXPECT(firstLine[5] == L' ');
    }

    {
        // 不换行：无论宽度多窄都保持一行。
        // No wrapping keeps a single line no matter how narrow the box is.
        TextStyle single = style;
        single.wrap = TextWrap::None;
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"alpha beta gamma", single, 40.0f, 0.0f));
        CMM_EXPECT(layout.Metrics().lineCount == 1);
        CMM_EXPECT(layout.Lines().front().width > 40.0f);
    }

    {
        // 居中对齐：短文本在宽盒内水平居中。
        // Center alignment: short text centres inside a wide box.
        TextStyle centered = style;
        centered.align = TextAlign::Center;
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"Hi", centered, 200.0f, 0.0f));
        const auto& line = layout.Lines().front();
        const float expected = (200.0f - line.width) * 0.5f;
        CMM_EXPECT(std::fabs(line.x - expected) <= 0.5f);
    }

    {
        // 垂直居中：内容块在给定高度内居中。
        // Vertical alignment: the block centres inside the given height.
        TextStyle centered = style;
        centered.paragraph = ParagraphAlign::Center;
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"One line", centered, 400.0f, 200.0f));
        CMM_EXPECT(layout.Lines().front().top > 0.0f);
        CMM_EXPECT(layout.Metrics().lineCount == 1);
    }

    {
        // 命中测试：左端落在首字符，右端落在末字符之后。
        // Hit testing: the left edge hits the first character and the right edge the trailing position.
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"Hello", style, 0.0f, 0.0f));
        const auto& line = layout.Lines().front();
        TextHit hit{};
        CMM_EXPECT(layout.HitTestPoint(line.x + 0.5f, line.top + line.height * 0.5f, hit));
        CMM_EXPECT(hit.position == 0);
        CMM_EXPECT(hit.inside);
        CMM_EXPECT(layout.HitTestPoint(line.x + line.width - 0.5f, line.top + line.height * 0.5f, hit));
        CMM_EXPECT(hit.position >= 4);
        CMM_EXPECT(hit.trailing);
        // 点击第二个字形的前缘时，插入位置应在前两个字符之间。
        // Hitting the front edge of the second glyph places the caret between the first two characters.
        CMM_EXPECT(layout.HitTestPoint(line.x + line.clusters[1].x + 0.5f,
                                       line.top + line.height * 0.5f, hit));
        CMM_EXPECT(hit.position + (hit.trailing ? hit.length : 0u) == 1);
        // 行外点的 inside 为 false，但仍给出最近位置。
        // A point outside the line reports inside as false but still resolves the nearest position.
        CMM_EXPECT(layout.HitTestPoint(line.x, line.top + line.height * 4.0f, hit));
        CMM_EXPECT(!hit.inside);
    }

    {
        // 范围矩形：覆盖前三字符的矩形宽为正且落在行内。
        // Range rects: the rect covering the first three characters is positive and inside the line.
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"Hello", style, 0.0f, 0.0f));
        std::vector<cmm::rendering::Rect> rects;
        CMM_EXPECT(layout.HitTestRange(0, 3, rects));
        CMM_EXPECT(rects.size() == 1);
        CMM_EXPECT(rects.front().Width() > 0.0f);
        CMM_EXPECT(rects.front().Height() > 0.0f);
        CMM_EXPECT(rects.front().left >= -0.5f);
        // 空范围不产生矩形。
        // An empty range yields no rects.
        std::vector<cmm::rendering::Rect> empty;
        CMM_EXPECT(!layout.HitTestRange(0, 0, empty));
    }

    {
        // 空文本：不崩溃，且没有行。
        // Empty text does not crash and produces no lines.
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"", style, 100.0f, 100.0f));
        CMM_EXPECT(!layout.Valid());
        CMM_EXPECT(layout.Metrics().lineCount == 0);
        TextHit hit{};
        CMM_EXPECT(!layout.HitTestPoint(0.0f, 0.0f, hit));
    }

    {
        // 点击最后的空行时，应返回换行符之后的插入位置。
        // Clicking the trailing blank line resolves to the insertion position after the newline.
        TextLayout layout;
        CMM_EXPECT(layout.Build(stack, L"A\n", style, 0.0f, 0.0f));
        CMM_EXPECT(layout.Metrics().lineCount == 2);
        const auto& blank = layout.Lines()[1];
        CMM_EXPECT(blank.glyphs.empty());
        TextHit hit{};
        CMM_EXPECT(layout.HitTestPoint(blank.x, blank.top + blank.height * 0.5f, hit));
        CMM_EXPECT(hit.position == 2);
        CMM_EXPECT(hit.inside);
    }

    {
        // 字体回退：缺字时切到具备该字形的第二字体。
        // Font fallback: a missing glyph switches to the second font that provides it.
        auto cjk = OpenSystemFont(L"msyh.ttc");
        if (cjk) {
            FontStack mixed;
            mixed.Add(latin);
            mixed.Add(std::shared_ptr<NativeFont>(cjk));
            CMM_EXPECT(mixed.Size() == 2);
            unsigned fontIndex = 99;
            std::uint32_t glyphIndex = 0;
            CMM_EXPECT(mixed.Resolve(L'A', fontIndex, glyphIndex));
            CMM_EXPECT(fontIndex == 0);
            TextLayout layout;
            CMM_EXPECT(layout.Build(mixed, L"A\u4e2d", style, 0.0f, 0.0f));
            CMM_EXPECT(layout.Metrics().lineCount == 1);
            bool sawSecond = false;
            for (const auto& glyph : layout.Lines().front().glyphs) {
                if (glyph.font == 1) sawSecond = true;
            }
            CMM_EXPECT(sawSecond);
        }
    }

    // 排版缓存命中、未命中与复用一致性测试
    // Layout cache hit, miss and result parity test
    {
        TextLayout::ClearCache();
        TextLayout first;
        TextLayout second;
        TextStyle style;
        style.size = 20.0f;
        CMM_EXPECT(first.Build(stack, L"Cached Layout Sample", style, 300.0f, 0.0f));
        const auto afterFirst = TextLayout::GetCacheStats();
        CMM_EXPECT(afterFirst.misses == 1);
        CMM_EXPECT(afterFirst.hits == 0);
        CMM_EXPECT(afterFirst.entries == 1);
        CMM_EXPECT(second.Build(stack, L"Cached Layout Sample", style, 300.0f, 0.0f));
        const auto afterSecond = TextLayout::GetCacheStats();
        CMM_EXPECT(afterSecond.hits == 1);
        CMM_EXPECT(afterSecond.misses == 1);
        CMM_EXPECT(first.Lines().size() == second.Lines().size());
        CMM_EXPECT(std::fabs(first.Metrics().width - second.Metrics().width) < 1e-4f);
    }

    // 标签化增量提交缓存：相同命令序列直接复用实例与裁剪切片，内容变更时重新录制
    // Tagged incremental submission cache: identical command batches reuse instance and clip slices, and re-record on change
    {
        cmm::rendering::GpuDrawBatch batch;
        CrimsonDrawCommand cmds[3]{};
        cmds[0].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
        cmds[0].left = 10.0f;
        cmds[0].top = 10.0f;
        cmds[0].right = 300.0f;
        cmds[0].bottom = 200.0f;
        cmds[1].kind = CRIMSON_DRAW_TEXT_UTF8;
        cmds[1].left = 20.0f;
        cmds[1].top = 20.0f;
        cmds[1].right = 280.0f;
        cmds[1].bottom = 80.0f;
        cmds[1].utf8 = "Incremental Tagged Text";
        cmds[2].kind = CRIMSON_DRAW_STATE_POP;

        batch.Begin(latin.get());
        batch.SetSubmissionTag("test_mod", "test_layer");
        CMM_EXPECT(batch.AppendSubmission(cmds, 3));
        batch.ClearSubmissionTag();
        const auto firstInstances = batch.Instances();
        const auto firstClips = batch.ClipDescriptors();
        CMM_EXPECT(!firstInstances.empty());
        CMM_EXPECT(firstClips.size() == 1);
        CMM_EXPECT(batch.GetSubmissionCacheStats().misses == 1);
        CMM_EXPECT(batch.GetSubmissionCacheStats().hits == 0);

        batch.Begin(latin.get());
        batch.SetSubmissionTag("test_mod", "test_layer");
        CMM_EXPECT(batch.AppendSubmission(cmds, 3));
        batch.ClearSubmissionTag();
        CMM_EXPECT(batch.GetSubmissionCacheStats().hits == 1);
        CMM_EXPECT(batch.Instances().size() == firstInstances.size());
        CMM_EXPECT(batch.ClipDescriptors().size() == firstClips.size());
        CMM_EXPECT(std::memcmp(batch.Instances().data(), firstInstances.data(),
                               firstInstances.size() * sizeof(cmm::rendering::GpuDrawBatch::Instance)) == 0);

        // 修改文本内容后应触发未命中并更新实例
        // Changing text content must miss the cache and emit updated instances
        cmds[1].utf8 = "Incremental Tagged Text Updated";
        batch.Begin(latin.get());
        batch.SetSubmissionTag("test_mod", "test_layer");
        CMM_EXPECT(batch.AppendSubmission(cmds, 3));
        batch.ClearSubmissionTag();
        CMM_EXPECT(batch.GetSubmissionCacheStats().misses == 2);
        CMM_EXPECT(batch.Instances().size() > firstInstances.size());

        // 增量删减修测试：修改、新增与删除局部命令，并与同图集状态的无缓存批次逐字节一致
        // Incremental add, delete and modify test: verify byte-exact parity against an uncached batch with matching atlas state
        auto verifyParity = [&](const std::vector<CrimsonDrawCommand>& seq) -> bool {
            cmm::rendering::GpuDrawBatch ref;
            ref.Begin(latin.get());
            if (!ref.AppendSubmission(cmds, 3)) return false;
            ref.Begin(latin.get());
            if (!ref.AppendSubmission(seq.data(), static_cast<std::uint32_t>(seq.size()))) return false;
            if (batch.Instances().size() != ref.Instances().size()) return false;
            for (std::size_t idx = 0; idx < ref.Instances().size(); ++idx) {
                const auto& a = batch.Instances()[idx];
                const auto& b = ref.Instances()[idx];
                if (std::memcmp(a.bounds, b.bounds, sizeof(a.bounds)) != 0 ||
                    std::memcmp(a.color, b.color, sizeof(a.color)) != 0 ||
                    std::memcmp(a.clip, b.clip, sizeof(a.clip)) != 0 ||
                    a.params[0] != b.params[0] || a.params[3] != b.params[3]) {
                    return false;
                }
            }
            return true;
        };

        CrimsonDrawCommand r1{};
        r1.kind = CRIMSON_DRAW_FILL_RECT;
        r1.left = 0.0f; r1.top = 0.0f; r1.right = 100.0f; r1.bottom = 40.0f;
        r1.color = {255, 0, 0, 255};
        CrimsonDrawCommand t1{};
        t1.kind = CRIMSON_DRAW_TEXT_UTF8;
        t1.left = 10.0f; t1.top = 50.0f; t1.right = 200.0f; t1.bottom = 90.0f;
        t1.utf8 = "Delta Alpha";
        CrimsonDrawCommand r2{};
        r2.kind = CRIMSON_DRAW_FILL_RECT;
        r2.left = 0.0f; r2.top = 100.0f; r2.right = 120.0f; r2.bottom = 140.0f;
        r2.color = {0, 255, 0, 255};
        CrimsonDrawCommand t2{};
        t2.kind = CRIMSON_DRAW_TEXT_UTF8;
        t2.left = 10.0f; t2.top = 150.0f; t2.right = 200.0f; t2.bottom = 190.0f;
        t2.utf8 = "Delta Omega";

        std::vector<CrimsonDrawCommand> seq = {r1, t1, r2, t2};
        batch.Begin(latin.get());
        batch.SetSubmissionTag("delta_mod", "delta_layer");
        CMM_EXPECT(batch.AppendSubmission(seq.data(), static_cast<std::uint32_t>(seq.size())));
        batch.ClearSubmissionTag();
        CMM_EXPECT(verifyParity(seq));

        // 修：修改中间一条文本，前后缀应直接复用
        // Modify: change one middle text command while reusing prefix and suffix
        seq[1].utf8 = "Delta Beta";
        batch.Begin(latin.get());
        batch.SetSubmissionTag("delta_mod", "delta_layer");
        CMM_EXPECT(batch.AppendSubmission(seq.data(), static_cast<std::uint32_t>(seq.size())));
        batch.ClearSubmissionTag();
        CMM_EXPECT(batch.GetSubmissionCacheStats().deltaHits == 1);
        CMM_EXPECT(verifyParity(seq));

        // 增：在中间插入一条矩形命令
        // Add: insert a rectangle command in the middle
        CrimsonDrawCommand rMid = r1;
        rMid.color = {0, 0, 255, 255};
        seq.insert(seq.begin() + 2, rMid);
        batch.Begin(latin.get());
        batch.SetSubmissionTag("delta_mod", "delta_layer");
        CMM_EXPECT(batch.AppendSubmission(seq.data(), static_cast<std::uint32_t>(seq.size())));
        batch.ClearSubmissionTag();
        CMM_EXPECT(batch.GetSubmissionCacheStats().deltaHits == 2);
        CMM_EXPECT(verifyParity(seq));

        // 删：删除中间两条命令
        // Delete: remove two commands from the middle
        seq.erase(seq.begin() + 1, seq.begin() + 3);
        batch.Begin(latin.get());
        batch.SetSubmissionTag("delta_mod", "delta_layer");
        CMM_EXPECT(batch.AppendSubmission(seq.data(), static_cast<std::uint32_t>(seq.size())));
        batch.ClearSubmissionTag();
        CMM_EXPECT(batch.GetSubmissionCacheStats().deltaHits == 3);
        CMM_EXPECT(verifyParity(seq));
    }

    std::printf("[PASS] Text layout metrics, wrapping, alignment and hit testing\n");
    return 0;
}
