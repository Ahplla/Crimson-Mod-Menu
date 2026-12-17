#include "crimson_mod_menu.hpp"
#include "cmm_headless_render.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>

namespace {

struct Pixel {
    float b, g, r, a;
};

Pixel BlendReference(Pixel source, Pixel destination, crimson::Blend mode) {
    const float sa = source.a;
    const float da = destination.a;
    float sourceFactor = 1.0f;
    float destinationFactor = 1.0f - sa;
    switch (mode) {
    case crimson::Blend::Clear: return {};
    case crimson::Blend::Src: return source;
    case crimson::Blend::Dst: return destination;
    case crimson::Blend::SrcOver: break;
    case crimson::Blend::DstOver: sourceFactor = 1.0f - da; destinationFactor = 1.0f; break;
    case crimson::Blend::SrcIn: sourceFactor = da; destinationFactor = 0.0f; break;
    case crimson::Blend::DstIn: sourceFactor = 0.0f; destinationFactor = sa; break;
    case crimson::Blend::SrcOut: sourceFactor = 1.0f - da; destinationFactor = 0.0f; break;
    case crimson::Blend::DstOut: sourceFactor = 0.0f; destinationFactor = 1.0f - sa; break;
    case crimson::Blend::SrcAtop: sourceFactor = da; destinationFactor = 1.0f - sa; break;
    case crimson::Blend::DstAtop: sourceFactor = 1.0f - da; destinationFactor = sa; break;
    case crimson::Blend::Xor: sourceFactor = 1.0f - da; destinationFactor = 1.0f - sa; break;
    case crimson::Blend::Add: destinationFactor = 1.0f; break;
    case crimson::Blend::Multiply:
    case crimson::Blend::Screen:
        for (unsigned i = 0; i < 3; ++i) {
            const float s = (&source.b)[i], d = (&destination.b)[i];
            (&source.b)[i] = mode == crimson::Blend::Multiply
                ? s * (1.0f - da) + d * (1.0f - sa) + s * d
                : s + d - s * d;
        }
        source.a = sa + da - sa * da;
        return source;
    }
    return {source.b * sourceFactor + destination.b * destinationFactor,
            source.g * sourceFactor + destination.g * destinationFactor,
            source.r * sourceFactor + destination.r * destinationFactor,
            source.a * sourceFactor + destination.a * destinationFactor};
}

std::uint8_t ToByte(float value) {
    value = (std::max)(0.0f, (std::min)(value, 1.0f));
    return static_cast<std::uint8_t>(std::lround(value * 255.0f));
}

bool Matches(const std::uint8_t* actual, Pixel expected) {
    return std::abs(int(actual[0]) - int(ToByte(expected.b))) <= 1 &&
           std::abs(int(actual[1]) - int(ToByte(expected.g))) <= 1 &&
           std::abs(int(actual[2]) - int(ToByte(expected.r))) <= 1 &&
           std::abs(int(actual[3]) - int(ToByte(expected.a))) <= 1;
}

}

// CPU Surface and headless reference pixels must match the shared C ABI mode indices.
// CPU Surface与无设备参考光栅器的像素结果必须对应统一C ABI的混合模式序号。
int TestBlendCpuHeadlessReferencePixels() {
    constexpr std::array<crimson::Blend, 15> modes{
        crimson::Blend::SrcOver, crimson::Blend::Multiply, crimson::Blend::Screen,
        crimson::Blend::Add, crimson::Blend::DstOut, crimson::Blend::DstIn,
        crimson::Blend::SrcIn, crimson::Blend::Clear, crimson::Blend::Src,
        crimson::Blend::Dst, crimson::Blend::DstOver, crimson::Blend::SrcOut,
        crimson::Blend::SrcAtop, crimson::Blend::DstAtop, crimson::Blend::Xor};
    constexpr std::array<int, 15> apiModes{
        CRIMSON_BLEND_NORMAL, CRIMSON_BLEND_MULTIPLY, CRIMSON_BLEND_SCREEN,
        CRIMSON_BLEND_ADD, CRIMSON_BLEND_DST_OUT, CRIMSON_BLEND_DST_IN,
        CRIMSON_BLEND_SRC_IN, CRIMSON_BLEND_CLEAR, CRIMSON_BLEND_SRC,
        CRIMSON_BLEND_DST, CRIMSON_BLEND_DST_OVER, CRIMSON_BLEND_SRC_OUT,
        CRIMSON_BLEND_SRC_ATOP, CRIMSON_BLEND_DST_ATOP, CRIMSON_BLEND_XOR};
    constexpr Pixel source{20.0f / 255.0f, 50.0f / 255.0f, 100.0f / 255.0f, 128.0f / 255.0f};
    constexpr Pixel destination{12.0f / 255.0f, 30.0f / 255.0f, 80.0f / 255.0f, 153.0f / 255.0f};

    for (std::size_t i = 0; i < modes.size(); ++i) {
        if (apiModes[i] != static_cast<int>(i)) {
            std::fprintf(stderr, "Blend ABI index order failed at index %zu\n", i);
            return 1;
        }
        crimson::DrawList list;
        crimson::Paint paint{{255, 255, 255, 255}, 0.0f};
        paint.blend = modes[i];
        list.Rect({0.0f, 0.0f}, {4.0f, 4.0f}, paint);
        const auto& commands = list.Commands();
        if (commands.size() != 1 || !commands[0].paint || commands[0].paint->blend_mode != apiModes[i]) {
            std::fprintf(stderr, "Blend mode mapping failed at index %zu\n", i);
            return 1;
        }

        crimson::Surface background(1, 1);
        crimson::Surface foreground(1, 1);
        background.Clear({133, 50, 20, 153});
        foreground.Clear({200, 100, 40, 128});
        background.Layer(foreground, 0, 0, modes[i]);
        const Pixel expected = BlendReference(source, destination, modes[i]);
        if (!Matches(background.Data(), expected)) {
            std::fprintf(stderr, "Blend pixel failed at API mode %d\n", apiModes[i]);
            return 1;
        }

        cmm::rendering::GpuDrawBatch batch;
        batch.Begin(nullptr);
        CrimsonDrawCommand draw{};
        draw.kind = CRIMSON_DRAW_FILL_RECT;
        draw.left = 0.0f;
        draw.top = 0.0f;
        draw.right = 1.0f;
        draw.bottom = 1.0f;
        draw.color = {133, 50, 20, 153};
        if (!batch.Append(&draw, 1)) return 1;
        CrimsonDrawPaint gpuPaint{};
        gpuPaint.struct_size = sizeof(gpuPaint);
        gpuPaint.blend_mode = apiModes[i];
        draw.color = {200, 100, 40, 128};
        draw.paint = &gpuPaint;
        if (!batch.Append(&draw, 1)) return 1;
        cmm::test::HeadlessTarget target;
        target.Resize(1, 1);
        std::uint8_t actual[4]{};
        if (!target.Draw(batch) || !target.Sample(0, 0, actual) || !Matches(actual, expected)) {
            std::fprintf(stderr, "Headless blend pixel reference failed at API mode %d\n", apiModes[i]);
            return 1;
        }
    }
    return 0;
}
