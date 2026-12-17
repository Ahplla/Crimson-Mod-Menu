#include "overlay/cmm_overlay_assets.h"
#include "overlay/ui/cmm_ui_texture.h"
#include "overlay/ui/cmm_ui_webp.h"
#include "resources/cmm_resource_ids.h"
#include "test_gfx_record.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace {

// 读取内嵌 WebP 素材的裁片；内嵌素材统一为 WebP，生产路径同样先走 libwebp，此处只保留该分支。
// Read a crop of an embedded WebP atlas; every embedded asset is WebP and the production path also takes
// the libwebp branch first, so only that branch is needed here.
bool ReadAtlasCrop(HMODULE module, int resourceId, int x, int y, int cropWidth, int cropHeight,
                       cmm::ui::UiTexturePixels& output) {
    output = {};
    const HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    const auto handle = resource ? LoadResource(module, resource) : nullptr;
    auto* bytes = handle ? static_cast<BYTE*>(LockResource(handle)) : nullptr;
    const DWORD size = SizeofResource(module, resource);
    if (!bytes || !size) return false;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> pixels;
    if (!cmm::ui::DecodeWebpBgra(bytes, size, width, height, pixels)) return false;
    if (x < 0 || y < 0 || x + cropWidth > static_cast<int>(width) || y + cropHeight > static_cast<int>(height))
        return false;
    output.width = static_cast<UINT>(cropWidth);
    output.height = static_cast<UINT>(cropHeight);
    output.bgra.resize(std::size_t(output.width) * output.height * 4);
    for (UINT row = 0; row < output.height; ++row) {
        const auto* source = pixels.data() + (std::size_t(y + static_cast<int>(row)) * width + std::size_t(x)) * 4;
        std::memcpy(output.bgra.data() + std::size_t(row) * output.width * 4, source, std::size_t(output.width) * 4);
    }
    return true;
}

// 实例纹理坐标换算回常驻界面图集的像素原点；绘制目标按图集尺寸归一化。
// Convert the instance texture coordinates back to a pixel origin in the resident UI atlas; the drawing
// target normalizes by the atlas size.
void AtlasOrigin(const cmm::rendering::GpuDrawBatch::Instance& instance, int& left, int& top) {
    left = static_cast<int>(std::lround(
        instance.texture[0] * cmm::rendering::GpuDrawBatch::UiAtlasWidth));
    top = static_cast<int>(std::lround(
        instance.texture[1] * cmm::rendering::GpuDrawBatch::UiAtlasHeight));
}

} // namespace

// [GameHTML] settingsview.html:66-69,318-321；[GameCSS] templatecommon.css:1535：验证生产三层材质，不另写一套合成器。
// [GameHTML] settingsview.html:66-69,318-321; [GameCSS] templatecommon.css:1535: test the three production materials without another compositor implementation.
int TestNativeRowMaterial() {
    using namespace cmm;
    using Surface = OverlayAssets::NativeGlow;
    using Instance = rendering::GpuDrawBatch::Instance;
#define ROW_CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Row material check failed at %d: %s\n", __LINE__, #condition); return 1; } } while (false)

    auto& assets = OverlayAssets::Instance();
    struct AssetScope { OverlayAssets& assets; ~AssetScope() { assets.ReleaseResources(); } } assetScope{assets};
    const auto module = GetModuleHandleW(nullptr);

    // [GameTexture] cd_itemslot_00.xml:2、cd_common_pattern_00.xml:17：直接读内嵌原图裁片作为颜色与轮廓参考。
    // [GameTexture] cd_itemslot_00.xml:2, cd_common_pattern_00.xml:17: read original embedded atlas crops as color and contour references.
    ui::UiTexturePixels ink, diagonal;
    ROW_CHECK(ReadAtlasCrop(module, IDR_TEX_ITEMSLOT_00, 1, 162, 1000, 102, ink));
    ROW_CHECK(ReadAtlasCrop(module, IDR_TEX_PATTERN_00, 818, 379, 60, 60, diagonal));
    ROW_CHECK(ink.width == 1000 && ink.height == 102 && diagonal.width == 60 && diagonal.height == 60);

    constexpr UINT width = 1000;
    const std::array<Surface,3> kinds{Surface::RowBase, Surface::RowDiagonal, Surface::RowFocus};
    // [GameHTML] settingsview.html:66,69；[GameCSS] templatecommon.css:1535：BGRA 顺序的真实 multiply 颜色。
    // [GameHTML] settingsview.html:66,69; [GameCSS] templatecommon.css:1535: actual multiply colors in BGRA channel order.
    const std::array<std::array<double,3>,3> tints{{{35,36,37}, {54,59,63}, {166,214,238}}};

    // 绘制目标把材质折算为一张常驻界面位图实例，像素留在图集里，因此断言直接读图集。
    // The drawing target folds the material into one resident UI-bitmap instance and keeps the pixels in
    // the atlas, so the assertions read the atlas.
    test::GfxRecord record;
    record.Attach(width, ink.height);
    auto& surface = record.surface;

    for (const UINT height : {53u, 102u}) {
        assets.ReleaseResources();
        ROW_CHECK(assets.LoadResources(&surface, module));
        const auto initialBuilds = assets.NativeSurfaceBuildCount();
        const auto render = [&](Surface kind, float opacity, int dx, int dy) {
            record.Begin();
            assets.DrawNativeGlow(&surface, kind,
                {float(dx),float(dy),float(dx)+width,float(dy)+height}, opacity);
            return record.batch.AcceptedAll();
        };
        const auto readAtlas = [&](const Instance& instance, UINT x, UINT y) {
            int left = 0, top = 0;
            AtlasOrigin(instance, left, top);
            const std::size_t index = (std::size_t(top) + y) * rendering::GpuDrawBatch::UiAtlasWidth +
                std::size_t(left) + x;
            return &record.batch.UiAtlas()[index * 4];
        };
        for (std::size_t layer = 0; layer < kinds.size(); ++layer) {
            ROW_CHECK(render(kinds[layer],1,0,0));
            const auto& instances = record.Instances();
            ROW_CHECK(instances.size() == 1);
            const auto& instance = instances.front();
            // 常驻界面位图实例（kind 6）记录目标矩形、颜色与图集子矩形。
            // The resident UI-bitmap instance (kind 6) records the destination rectangle, colour and atlas sub-rectangle.
            ROW_CHECK(instance.params[0] == 6.0f);
            ROW_CHECK(std::abs(instance.bounds[0]) < .01f && std::abs(instance.bounds[1]) < .01f);
            ROW_CHECK(std::abs(instance.bounds[2] - float(width)) < .01f);
            ROW_CHECK(std::abs(instance.bounds[3] - float(height)) < .01f);
            ROW_CHECK(instance.color[0] == 1.0f && instance.color[1] == 1.0f && instance.color[2] == 1.0f);
            ROW_CHECK(std::abs(instance.color[3] - 1.0f) < .001f);
            // 图集子矩形必须与材质尺寸一致，否则 1:1 的像素对应不成立。
            // The atlas sub-rectangle must match the material size, otherwise the 1:1 pixel correspondence fails.
            ROW_CHECK(std::lround((instance.texture[2]-instance.texture[0]) *
                rendering::GpuDrawBatch::UiAtlasWidth) == int(width));
            ROW_CHECK(std::lround((instance.texture[3]-instance.texture[1]) *
                rendering::GpuDrawBatch::UiAtlasHeight) == int(height));
            const auto built = assets.NativeSurfaceBuildCount();
            ROW_CHECK(built == initialBuilds+layer+1);

            // [GameHTML] settingsview.html:66,69：矩形内部必须有墨纹透明轮廓，102px 高时可与源像素直接对应。
            // [GameHTML] settingsview.html:66,69: ink leaves transparent contours inside the rectangle, with direct source-pixel correspondence at 102px height.
            unsigned transparent = 0, visible = 0, sourceHoles = 0, sourceInteriorHoles = 0, sourceSolid = 0, colorSignal = 0;
            double sourceColorError = 0, flatTintError = 0;
            for (UINT y = 0; y < height; ++y) for (UINT x = 0; x < width; ++x) {
                const auto* pixel = readAtlas(instance, x, y);
                const int alpha = pixel[3];
                if (alpha == 0) {
                    if (x > 0 && x+1 < width) ++transparent;
                    ROW_CHECK(pixel[0] == 0 && pixel[1] == 0 && pixel[2] == 0);
                }
                if (alpha >= 20) ++visible;
                for (unsigned c = 0; c < 3; ++c) ROW_CHECK(pixel[c] <= alpha);

                // 53px 缩放会混合相邻源行，单像素孔不一定保留；只验证采样足迹全透明或全不透明的不变量。
                // Scaling to 53px mixes adjacent source rows and can fill single-pixel holes; assert only fully transparent or opaque sampling footprints.
                const double sourceY = (double(y)+.5)*ink.height/height-.5;
                const UINT lowY = UINT(std::clamp(int(std::floor(sourceY)),0,int(ink.height)-1));
                const UINT highY = UINT(std::clamp(int(std::ceil(sourceY)),0,int(ink.height)-1));
                const BYTE lowAlpha = ink.bgra[(std::size_t(lowY)*width+x)*4+3];
                const BYTE highAlpha = ink.bgra[(std::size_t(highY)*width+x)*4+3];
                if (lowAlpha == 0 && highAlpha == 0) {
                    ++sourceHoles;
                    if (x > 0 && x+1 < width) ++sourceInteriorHoles;
                    ROW_CHECK(alpha == 0);
                }
                if (lowAlpha == 255 && highAlpha == 255) { ++sourceSolid; ROW_CHECK(alpha >= 24); }
                if (height != ink.height) continue;
                if (alpha < 30) continue;
                const auto& source = layer == 1 ? diagonal : ink;
                const std::size_t q = layer == 1 ? (std::size_t(y%60)*60+x%60)*4 : std::size_t(y)*width*4+x*4;
                double signal = 0;
                for (unsigned c = 0; c < 3; ++c) {
                    const double solid = tints[layer][c]*alpha/255;
                    const double expected = solid*source.bgra[q+c]/255;
                    ROW_CHECK(std::abs(pixel[c]-expected) <= 1.25);
                    signal = std::max(signal,solid-expected);
                }
                if (signal < .7) continue;
                ++colorSignal;
                for (unsigned c = 0; c < 3; ++c) {
                    const double solid = tints[layer][c]*alpha/255;
                    const double expected = solid*source.bgra[q+c]/255;
                    sourceColorError += std::pow(pixel[c]-expected,2);
                    flatTintError += std::pow(pixel[c]-solid,2);
                }
            }
            std::printf("[ROW] height=%u layer=%zu transparent=%u visible=%u sourceHoles=%u colorSignal=%u sourceError=%.6f flatError=%.6f\n",
                height,layer,transparent,visible,sourceHoles,colorSignal,sourceColorError,flatTintError);
            ROW_CHECK(sourceInteriorHoles > 0 && transparent >= sourceInteriorHoles);
            ROW_CHECK(sourceSolid > width*height/2 && visible >= sourceSolid);
            if (height == ink.height) {
                ROW_CHECK(sourceHoles > 500 && colorSignal > 10);
                ROW_CHECK(sourceColorError < flatTintError*.5);
            }

            // 相同尺寸与材质必须命中缓存；绝对位置变化只能平移目标矩形，不能移动局部渐变或图案相位。
            // Identical dimensions and material must hit the cache; absolute placement only moves the destination rectangle, never local gradients or pattern phase.
            ROW_CHECK(render(kinds[layer],1,0,0));
            ROW_CHECK(record.Instances().size() == 1 && assets.NativeSurfaceBuildCount() == built);
            ROW_CHECK(record.Instances().front().texture[0] == instance.texture[0] &&
                      record.Instances().front().texture[1] == instance.texture[1]);
            ROW_CHECK(render(kinds[layer],1,17,7));
            ROW_CHECK(assets.NativeSurfaceBuildCount() == built);
            ROW_CHECK(record.Instances().size() == 1);
            ROW_CHECK(std::abs(record.Instances().front().bounds[0] - 17.0f) < .01f &&
                      std::abs(record.Instances().front().bounds[1] - 7.0f) < .01f);
            ROW_CHECK(record.Instances().front().texture[0] == instance.texture[0] &&
                      record.Instances().front().texture[1] == instance.texture[1]);

            // DrawNativeGlow 接收已编码的绘制透明度，改变透明度不能重建材质，只改变实例颜色的 alpha。
            // DrawNativeGlow receives encoded drawing opacity; varying it must neither rebuild the surface nor change anything but the instance colour alpha.
            ROW_CHECK(render(kinds[layer],.37f,0,0));
            ROW_CHECK(assets.NativeSurfaceBuildCount() == built);
            ROW_CHECK(record.Instances().size() == 1);
            // 记录的 tint alpha 是 8 位通道：Pack 取 lround(0.37*255)=94，UiQuad 存 94/255，
            // 所以派生期望是 94/255 而不是浮点 0.37（量化误差 0.00137 已经超过旧的 .001 容差）。
            // The recorded tint alpha is an 8-bit channel: Pack rounds 0.37*255 to 94 and UiQuad stores 94/255,
            // so the derived expectation is 94/255 rather than the float 0.37 (the quantization error 0.00137
            // already exceeds the old .001 tolerance). The print keeps the actual value visible on failure.
            std::printf("[ROW] opacity .37 -> recorded alpha %.6f, derived 94/255 = %.6f\n",
                        record.Instances().front().color[3], 94.0f / 255.0f);
            ROW_CHECK(std::abs(record.Instances().front().color[3] - 94.0f / 255.0f) < 1e-6f);
            ROW_CHECK(record.Instances().front().texture[0] == instance.texture[0] &&
                      record.Instances().front().texture[1] == instance.texture[1]);
        }

        // 模拟多行交错绘制；所有行复用三份同尺寸材质，不允许每行重新合成或上传。
        // Simulate interleaved row draws; every row reuses the three same-sized materials without per-row composition or upload.
        const auto warmBuilds = assets.NativeSurfaceBuildCount();
        record.Begin();
        for (unsigned row = 0; row < 24; ++row) {
            const float y = float(row*3);
            for (const auto kind : kinds) assets.DrawNativeGlow(&surface,kind,{0,y,float(width),y+height},.5f);
        }
        ROW_CHECK(record.Instances().size() == 24 * kinds.size());
        ROW_CHECK(assets.NativeSurfaceBuildCount() == warmBuilds);
        // 与上面的 .37 同类：不透明度 .5 经 Pack 量化到 8 位 alpha（lround(0.5*255)=lround(127.5)=128，
        // 半值远离零舍入），UiQuad 存 128/255=0.501961，与 0.5 相差 0.00196，旧的 .001 容差永远无法成立。
        // Same class as the .37 case above: opacity .5 is quantised to an 8-bit alpha by Pack
        // (lround(0.5*255)=lround(127.5)=128, halves round away from zero), and UiQuad stores
        // 128/255=0.501961, which differs from 0.5 by 0.00196 — the old .001 tolerance could never hold.
        for (const auto& quad : record.Instances()) {
            if (std::abs(quad.color[3] - 128.0f / 255.0f) >= 1e-6f)
                std::printf("[ROW] opacity .5 -> recorded alpha %.6f, derived 128/255 = %.6f\n",
                            quad.color[3], 128.0f / 255.0f);
            ROW_CHECK(std::abs(quad.color[3] - 128.0f / 255.0f) < 1e-6f);
        }

        // 菜单的小按钮复用行材质；窄宽度适配不能因渐变量化失败而把三层全部变透明。
        // Small menu buttons reuse row materials; narrow-width adaptation must not make the layers transparent when gradient quantization is unsupported.
        for (const auto kind : kinds) {
            record.Begin();
            assets.DrawNativeGlow(&surface,kind,{12,0,212,float(height)},1);
            ROW_CHECK(record.Instances().size() == 1);
            const auto& narrow = record.Instances().front();
            ROW_CHECK(std::abs(narrow.bounds[0] - 12.0f) < .01f && std::abs(narrow.bounds[2] - 212.0f) < .01f);
            unsigned narrowVisible = 0;
            for (UINT y = 0; y < height; ++y) for (UINT x = 0; x < 200; ++x)
                narrowVisible += readAtlas(narrow, x, y)[3] > 10;
            ROW_CHECK(narrowVisible > 1000);
        }
        ROW_CHECK(assets.NativeSurfaceBuildCount() == warmBuilds+3);
    }
    std::printf("[PASS] TestNativeRowMaterial (real ink/diagonal RGB, 1000x53/102, translated bounds, stable cache)\n");
#undef ROW_CHECK
    return 0;
}
