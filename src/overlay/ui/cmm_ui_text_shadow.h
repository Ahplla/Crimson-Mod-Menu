#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <span>
#include <vector>
#include <emmintrin.h>

namespace cmm::ui {

// 复用滤波暂存区；坐标采样权重只按行列计算，不在每个像素重复 floor 与边界换算。
// Reuse filter scratch space; compute sampling weights per row and column instead of repeating floor and bounds arithmetic per pixel.
struct TextShadowFilterScratch {
    struct Sample { int first = -1, second = -1; float fraction = 0; };
    struct Pair { Sample minus, plus; };
    std::vector<float> horizontal;
    std::vector<Pair> columns, rows;
};

// [GameCSS] cdcommon_font.css:6 .font-title-main 的 text-shadow 第三个长度为 1px；DXIL font.dxil.txt:1570-1632 使用双线性九点加权。
// [GameCSS] cdcommon_font.css:6 .font-title-main uses 1px as the third text-shadow length; font.dxil.txt:1570-1632 uses nine weighted bilinear samples.
// 原生核为 [1,2,1] 的二维外积除以 16；透明边界避免字形边缘扩展成整块颜色。
// The native kernel is the outer product of [1,2,1] divided by 16; transparent boundaries prevent extending glyph edges into solid color.
inline bool FilterGameTextShadowCoverage(std::span<const uint8_t> coverage,
                                         uint32_t width, uint32_t height,
                                         float stepX, float stepY,
                                         std::vector<uint8_t>& filtered,
                                         TextShadowFilterScratch* reusable = nullptr) {
    filtered.clear();
    const size_t count = static_cast<size_t>(width) * height;
    if (width == 0 || height == 0 || coverage.size() != count ||
        width > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        height > static_cast<uint32_t>(std::numeric_limits<int>::max()) ||
        !std::isfinite(stepX) || !std::isfinite(stepY) || stepX < 0.0f || stepY < 0.0f)
        return false;
    TextShadowFilterScratch local;
    auto& scratch = reusable ? *reusable : local;
    scratch.horizontal.resize(count);
    scratch.columns.resize(width);
    scratch.rows.resize(height);
    const auto sampleAt = [](float position, uint32_t size) {
        TextShadowFilterScratch::Sample sample;
        if (position <= -1.0f || position >= static_cast<float>(size)) return sample;
        const int first = static_cast<int>(std::floor(position));
        sample.first = first;
        sample.second = first + 1 < static_cast<int>(size) ? first + 1 : -1;
        sample.fraction = position - static_cast<float>(first);
        return sample;
    };
    for (uint32_t x = 0; x < width; ++x)
        scratch.columns[x] = {sampleAt(static_cast<float>(x) - stepX, width), sampleAt(static_cast<float>(x) + stepX, width)};
    for (uint32_t y = 0; y < height; ++y)
        scratch.rows[y] = {sampleAt(static_cast<float>(y) - stepY, height), sampleAt(static_cast<float>(y) + stepY, height)};
    const auto sampleRow = [](const uint8_t* row, const TextShadowFilterScratch::Sample& sample) {
        const float a = sample.first >= 0 ? static_cast<float>(row[sample.first]) : 0.0f;
        const float b = sample.second >= 0 ? static_cast<float>(row[sample.second]) : 0.0f;
        return a + (b - a) * sample.fraction;
    };
    // [GameCSS] cdcommon_font.css:10 .font-text-main text-shadow：采样跨越整行时两侧均透明，整行走有界标量路径。
    // [GameCSS] cdcommon_font.css:10 .font-text-main text-shadow: when both taps fall outside the row, use bounded scalar sampling throughout.
    const bool spansRow = stepX >= static_cast<float>(width);
    const int dMinus = spansRow ? 0 : static_cast<int>(std::floor(-stepX));
    const int dPlus = spansRow ? 0 : static_cast<int>(std::floor(stepX));
    const uint32_t simdStart = spansRow ? width : static_cast<uint32_t>(-dMinus);
    const int maxEnd = static_cast<int>(width) - 1 - dPlus;
    const uint32_t simdEnd = maxEnd > static_cast<int>(simdStart) ? static_cast<uint32_t>(maxEnd) : simdStart;
    const auto vTwo = _mm_set1_ps(2.0f);
    const auto vQuarter = _mm_set1_ps(0.25f);
    const auto vZero = _mm_setzero_si128();
    const auto loadU8x4AsF32 = [&](const uint8_t* ptr) {
        std::uint32_t raw = 0;
        std::memcpy(&raw, ptr, sizeof(raw));
        const auto v8 = _mm_cvtsi32_si128(static_cast<int>(raw));
        const auto v16 = _mm_unpacklo_epi8(v8, vZero);
        const auto v32 = _mm_unpacklo_epi16(v16, vZero);
        return _mm_cvtepi32_ps(v32);
    };
    for (uint32_t y = 0; y < height; ++y) {
        const auto* row = coverage.data() + static_cast<size_t>(y) * width;
        auto* output = scratch.horizontal.data() + static_cast<size_t>(y) * width;
        uint32_t x = 0;
        for (; x < simdStart; ++x) {
            output[x] = (sampleRow(row, scratch.columns[x].minus) + 2.0f * row[x] +
                         sampleRow(row, scratch.columns[x].plus)) * 0.25f;
        }
        // 内部像素使用逐列精确小数权重与 SSE2 四像素并行，保证与标量路径逐位一致。
        // Interior pixels use exact per-column fractions with 4-wide SSE2 to remain bit-identical to the scalar path.
        for (; x + 4 <= simdEnd; x += 4) {
            const auto& c0 = scratch.columns[x];
            const auto& c1 = scratch.columns[x + 1];
            const auto& c2 = scratch.columns[x + 2];
            const auto& c3 = scratch.columns[x + 3];
            const auto vFracMinus = _mm_set_ps(c3.minus.fraction, c2.minus.fraction, c1.minus.fraction, c0.minus.fraction);
            const auto vFracPlus = _mm_set_ps(c3.plus.fraction, c2.plus.fraction, c1.plus.fraction, c0.plus.fraction);
            const auto m0 = loadU8x4AsF32(row + x + dMinus);
            const auto m1 = loadU8x4AsF32(row + x + dMinus + 1);
            const auto p0 = loadU8x4AsF32(row + x + dPlus);
            const auto p1 = loadU8x4AsF32(row + x + dPlus + 1);
            const auto c = loadU8x4AsF32(row + x);
            const auto m = _mm_add_ps(m0, _mm_mul_ps(_mm_sub_ps(m1, m0), vFracMinus));
            const auto p = _mm_add_ps(p0, _mm_mul_ps(_mm_sub_ps(p1, p0), vFracPlus));
            const auto res = _mm_mul_ps(_mm_add_ps(_mm_add_ps(m, _mm_mul_ps(vTwo, c)), p), vQuarter);
            _mm_storeu_ps(output + x, res);
        }
        for (; x < width; ++x) {
            output[x] = (sampleRow(row, scratch.columns[x].minus) + 2.0f * row[x] +
                         sampleRow(row, scratch.columns[x].plus)) * 0.25f;
        }
    }
    const auto rowAt = [&](int y) { return y < 0 ? nullptr : scratch.horizontal.data() + static_cast<size_t>(y) * width; };
    const auto sampleColumn = [](const float* first, const float* second, uint32_t x, float fraction) {
        const float a = first ? first[x] : 0.0f, b = second ? second[x] : 0.0f;
        return a + (b - a) * fraction;
    };
    filtered.resize(count);
    for (uint32_t y = 0; y < height; ++y) {
        const auto& pair = scratch.rows[y];
        const auto* minus0 = rowAt(pair.minus.first);
        const auto* minus1 = rowAt(pair.minus.second);
        const auto* plus0 = rowAt(pair.plus.first);
        const auto* plus1 = rowAt(pair.plus.second);
        const auto* center = rowAt(static_cast<int>(y));
        auto* output = filtered.data() + static_cast<size_t>(y) * width;
        uint32_t x = 0;
        // SSE2 只并行相同的运算顺序；先取整数再比较小数，保持 lround 的半值向上规则。
        // SSE2 parallelizes the same operation order; truncate then compare the fraction to preserve lround's positive tie rule.
        const auto load = [](const float* row, uint32_t offset) { return row ? _mm_loadu_ps(row + offset) : _mm_setzero_ps(); };
        const auto interpolate = [&](const float* first, const float* second, uint32_t offset, float fraction) {
            const auto a = load(first, offset), b = load(second, offset);
            return _mm_add_ps(a, _mm_mul_ps(_mm_sub_ps(b, a), _mm_set1_ps(fraction)));
        };
        for (; x + 4 <= width; x += 4) {
            const auto value = _mm_mul_ps(_mm_add_ps(_mm_add_ps(interpolate(minus0, minus1, x, pair.minus.fraction),
                _mm_mul_ps(_mm_set1_ps(2.0f), load(center, x))), interpolate(plus0, plus1, x, pair.plus.fraction)), _mm_set1_ps(0.25f));
            const auto integer = _mm_cvttps_epi32(value);
            const auto roundUp = _mm_cmpge_ps(_mm_sub_ps(value, _mm_cvtepi32_ps(integer)), _mm_set1_ps(0.5f));
            const auto rounded = _mm_sub_epi32(integer, _mm_castps_si128(roundUp));
            const auto packed = _mm_packus_epi16(_mm_packs_epi32(rounded, rounded), _mm_setzero_si128());
            const auto bytes = static_cast<std::uint32_t>(_mm_cvtsi128_si32(packed));
            std::memcpy(output + x, &bytes, sizeof(bytes));
        }
        for (; x < width; ++x) {
            const float value = (sampleColumn(minus0, minus1, x, pair.minus.fraction) + 2.0f * center[x] +
                                 sampleColumn(plus0, plus1, x, pair.plus.fraction)) * 0.25f;
            output[x] = static_cast<uint8_t>(std::clamp(std::lround(value), 0L, 255L));
        }
    }
    return true;
}

}
