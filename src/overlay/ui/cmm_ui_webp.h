#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

// 仓库内嵌的 libwebp 只提供解码；头文件按上游的 "src/..." 形式引用。
// The vendored libwebp provides decoding only; headers are referenced in upstream's "src/..." form.
#include "src/webp/decode.h"

namespace cmm::ui {

// RIFF 容器 + WEBP 标识，用于把 WebP 素材与 WIC 能解的其他格式区分开。
// RIFF container plus the WEBP tag, distinguishing WebP assets from the formats WIC can decode.
inline bool IsWebpImage(const void* data, std::size_t size) noexcept {
    if (!data || size < 12) return false;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    return std::memcmp(bytes, "RIFF", 4) == 0 && std::memcmp(bytes + 8, "WEBP", 4) == 0;
}

// 解码为直通 alpha 的 BGRA，与 WIC 的 32bppBGRA 保持一致，后续裁剪与合成逻辑无需区分来源格式。
// Decode to straight-alpha BGRA, matching WIC's 32bppBGRA so cropping and composition never branch on the source format.
inline bool DecodeWebpBgra(const void* data, std::size_t size, std::uint32_t& width, std::uint32_t& height,
                           std::vector<std::uint8_t>& bgra) {
    width = 0;
    height = 0;
    bgra.clear();
    if (!IsWebpImage(data, size)) return false;
    int decodedWidth = 0;
    int decodedHeight = 0;
    std::uint8_t* rgba = WebPDecodeRGBA(static_cast<const std::uint8_t*>(data), size, &decodedWidth, &decodedHeight);
    if (!rgba) return false;
    if (decodedWidth <= 0 || decodedHeight <= 0) {
        WebPFree(rgba);
        return false;
    }
    width = static_cast<std::uint32_t>(decodedWidth);
    height = static_cast<std::uint32_t>(decodedHeight);
    bgra.resize(std::size_t(width) * height * 4);
    for (std::size_t index = 0; index < bgra.size(); index += 4) {
        bgra[index + 0] = rgba[index + 2];
        bgra[index + 1] = rgba[index + 1];
        bgra[index + 2] = rgba[index + 0];
        bgra[index + 3] = rgba[index + 3];
    }
    WebPFree(rgba);
    return true;
}

// 直通 alpha 转预乘，供 CreateBitmapFromPixels 按预乘 BGRA 登记位图。
// Convert straight alpha to premultiplied so CreateBitmapFromPixels can register the bitmap as premultiplied BGRA.
inline void PremultiplyBgra(std::vector<std::uint8_t>& bgra) {
    for (std::size_t index = 0; index < bgra.size(); index += 4) {
        const std::uint32_t alpha = bgra[index + 3];
        for (std::size_t channel = 0; channel < 3; ++channel)
            bgra[index + channel] = static_cast<std::uint8_t>((bgra[index + channel] * alpha + 127) / 255);
    }
}

} // namespace cmm::ui
