// 文件用途：CR（Crimson Route）公共文字命令路径的实证验证 ——
// 1) CR 以单位变换、设备像素坐标提交 TEXT 命令（RouteInformation 卡片口径：居中/居中、
//    字号 15、默认无粗体无描边），验证每个 kind 4 字形实例的四边形都落在整数像素且
//    与图集区域 1:1（ quad 像素尺寸 == 图集区域像素尺寸），即不存在 GPU 双线性拉伸；
// 2) 在纯均匀缩放变换（1440p 的 4/3）下，公共命令与私有 AddLayout 发射逐像素一致
//    （公共路径必须与私有路径像素级匹配）；
// 3) 打印合成加粗在小字号下的边缘软化指标（embolden 在 hinting 之后执行会破坏网格拟合）。
// File purpose: empirical verification of the CR public text command route —
// 1) CR submits TEXT commands under an identity transform with device-pixel boxes (route
//    card convention: center/center, size 15, plain by default); verify every kind-4 glyph
//    instance lands on integer pixels with a quad exactly 1:1 with its atlas region (no GPU
//    bilinear stretch); 2) under a pure uniform scale (4/3 at 1440p) the public command and
//    the private AddLayout emitter match pixel for pixel; 3) print an edge-softness metric
//    for synthetic bold at small sizes (embolden runs after hinting and breaks grid fitting).
#include "rendering/cmm_gpu_draw.h"
#include "rendering/cmm_text_layout.h"
#include "cmm_headless_render.h"
#include "test_gfx_record.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

using cmm::rendering::GpuDrawBatch;
using Instance = cmm::rendering::GpuDrawBatch::Instance;
using cmm::rendering::Matrix;
using cmm::rendering::TextLayout;
using cmm::rendering::TextStyle;
using cmm::rendering::FontStack;

#define CR_TEXT_EXPECT(cond)                                                                   \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            std::printf("[FAIL] %s (%s:%d)\n", #cond, __FILE__, __LINE__);                     \
            return 1;                                                                          \
        }                                                                                      \
    } while (0)

// kind 4 字形实例是否整数定位且与图集区域 1:1：
// quad 像素宽高必须等于 UV 矩形折算回的图集像素宽高，否则就是 GPU 拉伸（模糊）。
// Whether a kind-4 glyph instance is integer-positioned and 1:1 with its atlas region: the
// quad pixel size must equal the atlas region size implied by the UV rect, otherwise the GPU
// stretches the bitmap (blur).
bool GlyphQuadIsOneToOne(const Instance& instance, char* why, std::size_t whySize) {
    const float quadW = instance.bounds[2] - instance.bounds[0];
    const float quadH = instance.bounds[3] - instance.bounds[1];
    const float regionW = (instance.texture[2] - instance.texture[0]) * float(GpuDrawBatch::AtlasWidth);
    const float regionH = (instance.texture[3] - instance.texture[1]) * float(GpuDrawBatch::AtlasHeight);
    const auto integer = [](float v) { return std::fabs(v - std::floor(v + 0.5f)) <= 0.001f; };
    if (!integer(instance.bounds[0]) || !integer(instance.bounds[1]) ||
        !integer(instance.bounds[2]) || !integer(instance.bounds[3])) {
        std::snprintf(why, whySize, "fractional bounds %.3f %.3f %.3f %.3f",
                      double(instance.bounds[0]), double(instance.bounds[1]),
                      double(instance.bounds[2]), double(instance.bounds[3]));
        return false;
    }
    if (std::fabs(quadW - regionW) > 0.01f || std::fabs(quadH - regionH) > 0.01f) {
        std::snprintf(why, whySize, "quad %.3fx%.3f vs region %.3fx%.3f (stretch!)",
                      double(quadW), double(quadH), double(regionW), double(regionH));
        return false;
    }
    return true;
}

// 统计字形蒙版的“软边”比例：覆盖率严格处于 (8,247) 的像素占非零像素的比例。
// Fraction of “soft edge” pixels in a glyph mask: coverage strictly inside (8,247) over nonzero pixels.
double SoftEdgeRatio(const cmm::rendering::GlyphMask& mask) {
    unsigned nonzero = 0, soft = 0;
    for (const auto coverage : mask.coverage) {
        if (!coverage) continue;
        ++nonzero;
        if (coverage > 8 && coverage < 247) ++soft;
    }
    return nonzero ? double(soft) / double(nonzero) : 0.0;
}

} // namespace

int TestCrTextRoute() {
    auto font = cmm::test::OpenLatinFont();
    if (!font) {
        std::printf("[SKIP] CrTextRoute: no system font available\n");
        return 0;
    }
    FontStack fonts;
    fonts.Add(font);

    const wchar_t* kText = L"755m ETA 20 min 59 sec";
    CrimsonColorRGBA white{255, 255, 255, 255};

    // ---- 1) CR 口径：单位变换 + 设备像素框 + 字号 15 + 居中/居中 ----
    // ---- 1) CR convention: identity transform + device-pixel box + size 15 + center/center ----
    {
        GpuDrawBatch batch;
        batch.Begin(font.get());
        batch.SetFonts(&fonts);
        CrimsonDrawTextParams params{};
        params.struct_size = sizeof(params);
        params.font_size = 15.0f;
        params.color = &white;
        params.shadowed = 0;
        params.text_alignment = 1;
        params.paragraph_alignment = 1;
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_TEXT_WIDE;
        command.wide = kText;
        command.left = 100.0f;
        command.top = 100.0f;
        command.right = 300.0f;
        command.bottom = 130.0f;
        command.text_style = &params;
        CR_TEXT_EXPECT(batch.Append(&command, 1));
        unsigned glyphs = 0;
        for (const auto& instance : batch.Instances()) {
            if (instance.params[0] != 4.0f) continue;
            ++glyphs;
            char why[128]{};
            CR_TEXT_EXPECT(GlyphQuadIsOneToOne(instance, why, sizeof(why)));
        }
        CR_TEXT_EXPECT(glyphs > 0);
        std::printf("[PASS] CrTextRoute identity: %u glyph quads, all integer and 1:1 (no GPU stretch)\n",
                    glyphs);
    }

    // ---- 2) 1440p 纯均匀缩放（4/3 + 平移）：公共命令 vs 私有 AddLayout 逐像素一致 ----
    // ---- 2) 1440p pure uniform scale (4/3 + translation): public command vs private AddLayout, pixel parity ----
    {
        constexpr float kScale = 4.0f / 3.0f;
        constexpr float kDx = 7.0f, kDy = 3.0f;
        Matrix viewport;
        viewport.m11 = viewport.m22 = kScale;
        viewport.dx = kDx;
        viewport.dy = kDy;

        // 公共路径：与 Surface::RouteText Same 的命令（逻辑坐标框，变换由批次基线提供）。
        // Public route: the same command Surface::RouteText builds (logical box, transform from the batch baseline).
        GpuDrawBatch publicBatch;
        publicBatch.Begin(font.get());
        publicBatch.SetFonts(&fonts);
        publicBatch.SetTransform(viewport);
        CrimsonDrawTextParams params{};
        params.struct_size = sizeof(params);
        params.font_size = 15.0f;
        params.color = &white;
        params.shadowed = 0;
        params.text_alignment = 1;
        params.paragraph_alignment = 1;
        CrimsonDrawCommand command{};
        command.kind = CRIMSON_DRAW_TEXT_WIDE;
        command.wide = kText;
        command.left = 40.0f;
        command.top = 60.0f;
        command.right = 40.0f + 260.0f;
        command.bottom = 60.0f + 40.0f;
        command.text_style = &params;
        CR_TEXT_EXPECT(publicBatch.Append(&command, 1));

        // 私有路径：与 Surface::DrawTextLayout 相同的发射（逻辑框排版，按 scale 栅格化）。
        // Private route: the same emission as Surface::DrawTextLayout (layout in the logical box, rasterized at scale).
        TextStyle style;
        style.size = 15.0f;
        style.align = cmm::rendering::TextAlign::Center;
        style.paragraph = cmm::rendering::ParagraphAlign::Center;
        style.wrap = cmm::rendering::TextWrap::Wrap;
        TextLayout layout;
        CR_TEXT_EXPECT(layout.Build(fonts, kText, style, 260.0f, 40.0f));
        GpuDrawBatch privateBatch;
        privateBatch.Begin(font.get());
        privateBatch.SetFonts(&fonts);
        const cmm::rendering::Rect clip{0.0f, 0.0f, 2560.0f, 1440.0f};
        CR_TEXT_EXPECT(privateBatch.AddLayout(layout, 40.0f * kScale + kDx, 60.0f * kScale + kDy,
                                              kScale, white, clip, 0, &fonts, 0.0f, nullptr));

        // 逐像素比较：两个批次分别光栅化到同一尺寸画布，像素必须完全一致。
        // Pixel comparison: rasterize both batches onto same-size canvases; pixels must match exactly.
        cmm::test::HeadlessTarget publicTarget, privateTarget;
        publicTarget.Resize(2560, 1440);
        privateTarget.Resize(2560, 1440);
        CR_TEXT_EXPECT(publicTarget.Draw(publicBatch));
        CR_TEXT_EXPECT(privateTarget.Draw(privateBatch));
        const auto& a = publicTarget.Pixels();
        const auto& b = privateTarget.Pixels();
        CR_TEXT_EXPECT(a.size() == b.size());
        std::size_t differing = 0;
        unsigned maxDelta = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            const unsigned delta = static_cast<unsigned>(std::abs(int(a[i]) - int(b[i])));
            if (!delta) continue;
            ++differing;
            if (delta > maxDelta) maxDelta = delta;
        }
        std::printf("[INFO] CrTextRoute 4/3 scale parity: differing bytes=%zu maxDelta=%u\n",
                    differing, maxDelta);
        CR_TEXT_EXPECT(differing == 0);

        // 公共路径在纯缩放下必须按设备字号栅格化（deviceText）：quad 尺寸等于 scale 倍字号的蒙版。
        // The public route must rasterize at the device size under pure scale (deviceText):
        // quad size equals the mask rasterized at size * scale.
        unsigned glyphs = 0;
        for (const auto& instance : publicBatch.Instances()) {
            if (instance.params[0] != 4.0f) continue;
            ++glyphs;
            char why[128]{};
            CR_TEXT_EXPECT(GlyphQuadIsOneToOne(instance, why, sizeof(why)));
        }
        CR_TEXT_EXPECT(glyphs > 0);
        std::printf("[PASS] CrTextRoute 4/3 scale: %u glyph quads rasterized at device size, pixel parity with private path\n",
                    glyphs);
    }

    // ---- 3) 合成加粗的边缘软化指标（仅打印，供报告使用）----
    // ---- 3) Synthetic bold edge-softness metric (printed for the report) ----
    {
        std::vector<cmm::rendering::PositionedGlyph> glyphs;
        CR_TEXT_EXPECT(font->ShapeLine("Hamburgefonts", 15.0f, glyphs));
        double plainSoft = 0.0, boldSoft = 0.0;
        unsigned counted = 0;
        for (const auto& placed : glyphs) {
            cmm::rendering::GlyphMask plain, bold;
            if (!font->Rasterize(placed.index, 15.0f, plain, false)) continue;
            if (!font->Rasterize(placed.index, 15.0f, bold, true)) continue;
            if (!plain.width || !plain.height) continue;
            plainSoft += SoftEdgeRatio(plain);
            boldSoft += SoftEdgeRatio(bold);
            ++counted;
        }
        if (counted) {
            std::printf("[INFO] CrTextRoute bold softness @15px: plain=%.3f bold=%.3f (higher = softer edges)\n",
                        plainSoft / counted, boldSoft / counted);
        }
    }

    std::printf("[PASS] CrTextRoute\n");
    return 0;
}
