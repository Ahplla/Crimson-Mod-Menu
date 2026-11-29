#pragma once

#include "cmm_ui_webp.h"

#include <d2d1.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace cmm::ui {

// [GameCSS] templatecommon.css:1535,1538 与 cdcommon.css:75 的 multiply 同时保留源 RGB 和 alpha。
// [GameCSS] templatecommon.css:1535,1538 and cdcommon.css:75 multiply preserves both source RGB and alpha.
struct UiTexturePixels {
    UINT width = 0, height = 0;
    std::vector<std::uint8_t> bgra;
};

inline bool ReadUiTextureCrop(IWICImagingFactory* wic, HMODULE module, int resourceId,
                               const WICRect& crop, UiTexturePixels& output) {
    output = {};
    if (!wic || !module || crop.Width <= 0 || crop.Height <= 0) return false;
    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!resource) return false;
    const auto handle = LoadResource(module, resource);
    auto* bytes = handle ? static_cast<BYTE*>(LockResource(handle)) : nullptr;
    const DWORD size = SizeofResource(module, resource);
    if (!bytes || !size) return false;
    // 内嵌素材以 WebP 存放，WIC 不支持该格式，先走 libwebp；裁剪语义与 WIC 分支完全一致。
    // Embedded assets are WebP, which WIC does not support, so try libwebp first; the crop semantics match the WIC branch.
    std::uint32_t webpWidth = 0;
    std::uint32_t webpHeight = 0;
    std::vector<std::uint8_t> webpPixels;
    if (IsWebpImage(bytes, size)) {
        if (!DecodeWebpBgra(bytes, size, webpWidth, webpHeight, webpPixels)) return false;
        if (crop.X < 0 || crop.Y < 0 || crop.X + crop.Width > static_cast<INT>(webpWidth) ||
            crop.Y + crop.Height > static_cast<INT>(webpHeight)) return false;
        output.width = static_cast<UINT>(crop.Width);
        output.height = static_cast<UINT>(crop.Height);
        output.bgra.resize(std::size_t(output.width) * output.height * 4);
        for (UINT row = 0; row < output.height; ++row) {
            const auto* source = webpPixels.data() +
                (std::size_t(crop.Y + static_cast<INT>(row)) * webpWidth + static_cast<std::size_t>(crop.X)) * 4;
            std::memcpy(output.bgra.data() + std::size_t(row) * output.width * 4, source, std::size_t(output.width) * 4);
        }
        return true;
    }
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(wic->CreateStream(&stream)) || FAILED(stream->InitializeFromMemory(bytes, size)) ||
        FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone,
                                     nullptr, 0.0, WICBitmapPaletteTypeCustom))) return false;
    output.width = static_cast<UINT>(crop.Width); output.height = static_cast<UINT>(crop.Height);
    output.bgra.resize(std::size_t(output.width) * output.height * 4);
    if (FAILED(converter->CopyPixels(&crop, output.width * 4, static_cast<UINT>(output.bgra.size()), output.bgra.data()))) {
        output = {}; return false;
    }
    return true;
}

// [GameCSS] templatecommon.css:1538 background-blend-mode:multiply：源颜色乘 tint 后仅预乘一次 alpha。
// [GameCSS] templatecommon.css:1538 background-blend-mode:multiply: multiply source color by tint, then premultiply alpha once.
inline void MultiplyUiTexture(const UiTexturePixels& source, const D2D1_COLOR_F& tint,
                               std::vector<std::uint8_t>& output) {
    output.resize(source.bgra.size());
    const float channels[3] = {tint.b, tint.g, tint.r};
    for (std::size_t p = 0; p < source.bgra.size(); p += 4) {
        const float a = source.bgra[p + 3] / 255.0f * std::clamp(tint.a, 0.0f, 1.0f);
        for (int c = 0; c < 3; ++c) output[p + c] = static_cast<std::uint8_t>(
            std::lround(source.bgra[p + c] * std::clamp(channels[c], 0.0f, 1.0f) * a));
        output[p + 3] = static_cast<std::uint8_t>(std::lround(255.0f * a));
    }
}

// [GameCSS] knowledgepanel2.css:174 #KnowledgeInfoDiscriptionText：背景色与底图以 multiply 合成且结果不透明。
// [GameCSS] knowledgepanel2.css:174 #KnowledgeInfoDiscriptionText: background color and image multiply into an opaque result.
// 按 CSS 的分层覆盖计算：底图不透明处乘上底色，其余位置保留底色本身。
// The layered CSS coverage keeps the base color where the image is transparent and multiplies it where the image is opaque.
inline void MultiplyUiTextureOverBase(const UiTexturePixels& source, const D2D1_COLOR_F& base,
                                       std::vector<std::uint8_t>& output) {
    output.resize(source.bgra.size());
    const float baseChannels[3] = {base.b, base.g, base.r};
    for (std::size_t p = 0; p < source.bgra.size(); p += 4) {
        const float a = source.bgra[p + 3] / 255.0f;
        for (int c = 0; c < 3; ++c) {
            const float baseValue = std::clamp(baseChannels[c], 0.0f, 1.0f);
            const float blended = baseValue * (1.0f - a) + baseValue * (source.bgra[p + c] / 255.0f) * a;
            output[p + c] = static_cast<std::uint8_t>(std::lround(255.0f * blended));
        }
        output[p + 3] = 255u;
    }
}

// [GameCSS] knowledgepanel2.css:163,188、templatecommon.css:588：源图按平铺铺放后，用遮罩 alpha、不透明度、multiply 底色与边缘渐隐合成预乘像素。
// [GameCSS] knowledgepanel2.css:163,188, templatecommon.css:588: lay the source out (tiled or 1:1) and compose premultiplied pixels with mask alpha, opacity, a multiply tint and edge fades.
inline bool ComposeMaskedLayer(const UiTexturePixels& source, bool tile,
                               const UiTexturePixels* mask, float opacity, const D2D1_COLOR_F* tint,
                               float fadeX, float fadeY, UINT width, UINT height, UiTexturePixels& output) {
    output = {};
    if (!source.width || !source.height || !width || !height) return false;
    // 非平铺时源图必须与目标等大，合成保持 1:1 像素对应。
    // A non-tiled source must match the target size so composition stays pixel for pixel.
    if (!tile && (source.width != width || source.height != height)) return false;
    if (mask && (mask->width != width || mask->height != height)) return false;
    output.width = width; output.height = height;
    output.bgra.assign(std::size_t(width) * height * 4, 0);
    const float channels[3] = {
        std::clamp(tint ? tint->b : 1.0f, 0.0f, 1.0f),
        std::clamp(tint ? tint->g : 1.0f, 0.0f, 1.0f),
        std::clamp(tint ? tint->r : 1.0f, 0.0f, 1.0f)};
    for (UINT y = 0; y < height; ++y) {
        for (UINT x = 0; x < width; ++x) {
            const UINT sx = tile ? x % source.width : x;
            const UINT sy = tile ? y % source.height : y;
            const std::size_t si = (std::size_t(sy) * source.width + sx) * 4;
            float alpha = opacity * (source.bgra[si + 3] / 255.0f);
            if (mask) {
                const std::size_t mi = (std::size_t(y) * mask->width + x) * 4;
                alpha *= mask->bgra[mi + 3] / 255.0f;
            }
            // 渐隐带按到最近边缘的距离线性收边，等价于 CSS 的 mask-gradient-width。
            // Each fade band ramps linearly from the nearest edge, matching CSS mask-gradient-width.
            if (fadeX > 0.0f)
                alpha *= std::min(1.0f, std::min(static_cast<float>(x), static_cast<float>(width - 1 - x)) / fadeX);
            if (fadeY > 0.0f)
                alpha *= std::min(1.0f, std::min(static_cast<float>(y), static_cast<float>(height - 1 - y)) / fadeY);
            alpha = std::clamp(alpha, 0.0f, 1.0f);
            const std::size_t di = (std::size_t(y) * width + x) * 4;
            for (int c = 0; c < 3; ++c)
                output.bgra[di + c] = static_cast<std::uint8_t>(
                    std::lround(255.0f * (source.bgra[si + c] / 255.0f) * channels[c] * alpha));
            output.bgra[di + 3] = static_cast<std::uint8_t>(std::lround(255.0f * alpha));
        }
    }
    return true;
}

}
