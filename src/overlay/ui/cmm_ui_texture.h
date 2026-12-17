#pragma once

#include "rendering/cmm_gfx.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// 本文件：界面纹理像素缓冲声明 —— 只保留直通 alpha 的 BGRA 数据，解码与合成由调用方完成
// This file: the UI texture pixel buffer — only the straight-alpha BGRA data, with decoding and composition
// left to the caller

namespace cmm::ui {

// [GameCSS] templatecommon.css:1535,1538 与 cdcommon.css:75 的 multiply 同时保留源 RGB 和 alpha。
// [GameCSS] templatecommon.css:1535,1538 and cdcommon.css:75 multiply preserves both source RGB and alpha.
struct UiTexturePixels {
    unsigned width = 0;
    unsigned height = 0;
    std::vector<std::uint8_t> bgra;
};

// 将直通 alpha BGRA 图像着色为预乘 BGRA，保留源图与乘算色的 alpha。
// Tint a straight-alpha BGRA image into premultiplied BGRA while preserving source and tint alpha.
inline bool MultiplyUiTexture(const UiTexturePixels& source, const gfx::Color& tint,
                              std::vector<std::uint8_t>& output) {
    if (!source.width || !source.height || source.width > UINT32_MAX / 4u ||
        source.height > SIZE_MAX / (static_cast<std::size_t>(source.width) * 4u) ||
        source.bgra.size() != static_cast<std::size_t>(source.width) * source.height * 4u ||
        !std::isfinite(tint.r) || !std::isfinite(tint.g) || !std::isfinite(tint.b) || !std::isfinite(tint.a))
        return false;
    output.resize(source.bgra.size());
    const auto unit = [](float value) { return std::clamp(value, 0.0f, 1.0f); };
    const float multiplier[3]{unit(tint.b), unit(tint.g), unit(tint.r)};
    const float tintAlpha = unit(tint.a);
    for (std::size_t i = 0; i < source.bgra.size(); i += 4) {
        const float alpha = (source.bgra[i + 3] / 255.0f) * tintAlpha;
        for (int channel = 0; channel < 3; ++channel) {
            const float straight = source.bgra[i + channel] / 255.0f;
            output[i + channel] = static_cast<std::uint8_t>(std::lround(straight * multiplier[channel] * alpha * 255.0f));
        }
        output[i + 3] = static_cast<std::uint8_t>(std::lround(alpha * 255.0f));
    }
    return true;
}

// 将交互气泡纹理双线性缩放到目标尺寸，拒绝空图及不匹配的像素长度。
// Bilinearly resize an interaction bubble texture to the requested dimensions, rejecting empty or malformed input.
inline bool StretchInteractionBubbleLayer(const UiTexturePixels& source, unsigned width, unsigned height,
                                         UiTexturePixels& output) {
    if (!width || !height || !source.width || !source.height || width > SIZE_MAX / 4u ||
        height > SIZE_MAX / (static_cast<std::size_t>(width) * 4u) ||
        source.width > SIZE_MAX / 4u || source.height > SIZE_MAX / (static_cast<std::size_t>(source.width) * 4u) ||
        source.bgra.size() != static_cast<std::size_t>(source.width) * source.height * 4u) return false;
    output.width = width;
    output.height = height;
    output.bgra.resize(static_cast<std::size_t>(width) * height * 4u);
    for (unsigned y = 0; y < height; ++y) {
        const float sy = height == 1 ? 0.0f : static_cast<float>(y) * (source.height - 1) / (height - 1);
        const unsigned y0 = static_cast<unsigned>(sy);
        const unsigned y1 = (std::min)(y0 + 1, source.height - 1);
        const float fy = sy - y0;
        for (unsigned x = 0; x < width; ++x) {
            const float sx = width == 1 ? 0.0f : static_cast<float>(x) * (source.width - 1) / (width - 1);
            const unsigned x0 = static_cast<unsigned>(sx);
            const unsigned x1 = (std::min)(x0 + 1, source.width - 1);
            const float fx = sx - x0;
            const std::size_t dst = (static_cast<std::size_t>(y) * width + x) * 4u;
            const std::size_t p00 = (static_cast<std::size_t>(y0) * source.width + x0) * 4u;
            const std::size_t p10 = (static_cast<std::size_t>(y0) * source.width + x1) * 4u;
            const std::size_t p01 = (static_cast<std::size_t>(y1) * source.width + x0) * 4u;
            const std::size_t p11 = (static_cast<std::size_t>(y1) * source.width + x1) * 4u;
            for (unsigned channel = 0; channel < 4; ++channel) {
                const float top = std::lerp(static_cast<float>(source.bgra[p00 + channel]),
                                            static_cast<float>(source.bgra[p10 + channel]), fx);
                const float bottom = std::lerp(static_cast<float>(source.bgra[p01 + channel]),
                                               static_cast<float>(source.bgra[p11 + channel]), fx);
                output.bgra[dst + channel] = static_cast<std::uint8_t>(std::lround(std::lerp(top, bottom, fy)));
            }
        }
    }
    return true;
}

} // namespace cmm::ui
