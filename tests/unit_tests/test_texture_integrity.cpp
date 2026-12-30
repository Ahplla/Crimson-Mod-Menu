#include "resources/cmm_resource_ids.h"
#include "overlay/ui/cmm_ui_webp.h"
#include "overlay/cmm_overlay_assets.h"

#include <windows.h>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

// 内嵌图片为 WebP（有损 q90、alpha 无损），由 scripts/build-textures.py 从游戏原始素材重新生成；
// 指纹锁定生成结果，任何素材漂移或未重新生成都会被这里拦下。
// Embedded images are lossy-q90 WebP with lossless alpha, regenerated from the retail game assets by
// scripts/build-textures.py; the fingerprints pin that output so any asset drift or missing regeneration fails here.
int TestEmbeddedTextureIntegrity() {
    struct Expected { int id; UINT width, height; std::uint64_t hash, alphaHash; };
    const Expected expected[] = {
        {IDR_TEX_COMMON_BG_00, 1024, 1024, 0xd51cc0935debec28ull, 0xda381fc63128a85full},
        {IDR_TEX_KEYGUIDE_00, 1024, 1024, 0xd2e78a7d3a1e98aaull, 0x89ec490dd7de4dbaull},
        {IDR_TEX_KEYGUIDE_01, 1024, 1024, 0x3db8a45642501dcdull, 0x9c769c086e264f55ull},
        {IDR_TEX_ICON_COMMON_00, 1024, 1024, 0x92fee136e8a5e40dull, 0xfa3c4de7defb77d2ull},
        {IDR_TEX_ITEMSLOT_00, 1024, 1024, 0x221001ada0e3dcc1ull, 0xfa9d24f15b2f5495ull},
        {IDR_TEX_PATTERN_00, 1024, 1024, 0x7857d735a86e6802ull, 0xa9b5d742c73d38c3ull},
        {IDR_TEX_MAINMENU_DIMMED, 256, 256, 0x13d03d3684b8d89aull, 0x80372d417c3c2962ull},
        {IDR_TEX_CURSOR_DEFAULT, 32, 32, 0x0a1bbe0a8826a68dull, 0x6026cd902c00d933ull},
        {IDR_TEX_COMMON_00, 1024, 1024, 0xae924b059b4e3542ull, 0x49aecdaf44049152ull},
        {IDR_TEX_NOISE_DARK, 256, 256, 0x5ad95ca46b2d7391ull, 0xb9f13a0aa87f2325ull},
        {IDR_TEX_NOISE_GAUGEBACK, 256, 256, 0x9efae7ba7af4a549ull, 0xb9f13a0aa87f2325ull},
        {IDR_TEX_DIAG_BAND, 60, 60, 0x94aacba4f1dd7cc1ull, 0xa71c5630295c7e55ull},
        {IDR_TEX_MATERIAL_NOISE_COMMON, 1024, 1024, 0xddbb1e7851c15e20ull, 0x46b058c041865e30ull},
        // [GameCSS] settingsview.css:40-44：原创 Tt 字体图标，16 个图标 × 4 种状态，与游戏素材无关。
        // [GameCSS] settingsview.css:40-44: the original Tt font icons, 16 icons x 4 states, unrelated to game assets.
        {IDR_TEX_FUNCTION_ICONS, 2048, 512, 0xfe15a3db63568173ull, 0x69f1024df237841dull},
        {IDR_TEX_ITEMQUICKSLOT_03, 1024, 1024, 0xd67f4c44305c3869ull, 0xc6bffed089ce07cfull},
        {IDR_TEX_ABOUT_ICON, 1024, 1024, 0x9b278f596b2647dbull, 0x96250839336221d8ull},
        // [GameXML] cd_ink_bg_03.xml:2：Toast 标签水墨带 cd_ink_bg_label_01_alpha 的 1:1 裁切。
        // [GameXML] cd_ink_bg_03.xml:2: the Toast label ink strip, a 1:1 crop of cd_ink_bg_label_01_alpha.
        {IDR_TEX_TOAST_INK_LABEL, 500, 106, 0xd4ec32bc07d4af15ull, 0x30bde40e5a886165ull},
        // [GameXML] cd_ink_bg_02.xml:8、cd_image_knowledgeimage_character.xml:736、cd_tootip_decoline.xml:1：
        // 知识弹窗素材从游戏 DDS 重新取出并缩放到运行时的 330/330/318px。
        // [GameXML] cd_ink_bg_02.xml:8, cd_image_knowledgeimage_character.xml:736, cd_tootip_decoline.xml:1:
        // knowledge popup sources re-extracted from the game DDS and scaled to the runtime 330/330/318px.
        {IDR_TEX_KNOWLEDGE_INK_MASK, 330, 330, 0xee3a4c4181aa521bull, 0xaf80f73d2d210ed3ull},
        {IDR_TEX_KNOWLEDGE_CHARACTER_BG, 330, 330, 0xff211e87b9294130ull, 0x5432d4a9e1428371ull},
        {IDR_TEX_TOOLTIP_DECOLINE, 318, 318, 0xdf7f764916e7e987ull, 0x14e69f2acd036f11ull},
        // [GameXML] cd_hud_itemquickslot_02.xml:1 GetRect="1,1,900,900"；[GameCSS] templatecommon.css:1893 #333030 正片叠底：
        // 整页内容按游戏矩形保留（不裁切），烘焙后缩到 650px 轮盘盒。
        // [GameXML] cd_hud_itemquickslot_02.xml:1 GetRect="1,1,900,900"; [GameCSS] templatecommon.css:1893 #333030 multiply:
        // the page is kept whole as the game's rect defines it (no cropping), baked and scaled into the 650px wheel box.
        {IDR_TEX_ITEMQUICKSLOT_WASH, 650, 650, 0x51e6baad903f37f2ull, 0x14e8fa10bc6a4109ull},
        // [GameXML] texture/cd_uitexture_interaction_00.xml:1-6；[GameCSS] templatecommon.css:355-363：
        // 交互气泡普通与按下态底板的整页原图，数目与图集资源表同为 21。
        // [GameXML] texture/cd_uitexture_interaction_00.xml:1-6; [GameCSS] templatecommon.css:355-363:
        // whole-page source for the normal and pressed interaction-bubble plates, bringing the atlas table to 21 entries.
        {IDR_TEX_INTERACTION_00, 1024, 1024, 0x52346a1ec2006479ull, 0x7c4f6b8241e2b63dull},
    };
#define TEXTURE_CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Texture integrity failed at line %d: %s\n", __LINE__, #condition); return 1; \
} } while (false)
    const auto module = GetModuleHandleW(nullptr);
    const auto cursor = cmm::OverlayAssets::Instance().GetSystemMenuCursor(module);
    ICONINFO info{};
    TEXTURE_CHECK(cursor && GetIconInfo(cursor, &info));
    const bool valid = !info.fIcon && info.xHotspot == 0 && info.yHotspot == 0 && info.hbmColor;
    if (info.hbmColor) DeleteObject(info.hbmColor);
    if (info.hbmMask) DeleteObject(info.hbmMask);
    TEXTURE_CHECK(valid);
    std::uint64_t totalBytes = 0;
    for (const auto& item : expected) {
        const auto resource = FindResourceW(module, MAKEINTRESOURCEW(item.id), RT_RCDATA);
        TEXTURE_CHECK(resource);
        const DWORD size = SizeofResource(module, resource);
        const auto loaded = LoadResource(module, resource);
        auto* bytes = loaded ? static_cast<BYTE*>(LockResource(loaded)) : nullptr;
        TEXTURE_CHECK(bytes && size >= 12 && std::memcmp(bytes, "RIFF", 4) == 0 &&
                      std::memcmp(bytes + 8, "WEBP", 4) == 0);
        totalBytes += size;
        std::uint32_t width = 0, height = 0;
        std::vector<std::uint8_t> pixels;
        TEXTURE_CHECK(cmm::ui::DecodeWebpBgra(bytes, size, width, height, pixels));
        TEXTURE_CHECK(width == item.width && height == item.height);
        std::uint64_t hash = 14695981039346656037ull;
        for (const auto byte : pixels) { hash ^= byte; hash *= 1099511628211ull; }
        if (hash != item.hash) {
            std::fprintf(stderr, "Resource %d changed pixels: expected %016llx, got %016llx\n", item.id, item.hash, hash);
            return 1;
        }
        // WebP 的 alpha 以无损方式存储，因此 alpha 指纹仍独立约束遮罩轮廓。
        // WebP stores alpha losslessly, so the alpha fingerprint still constrains mask contours on its own.
        std::uint64_t alphaHash = 14695981039346656037ull;
        std::uint64_t greenHash = 14695981039346656037ull;
        for (std::size_t index = 0; index < pixels.size(); index += 4) {
            alphaHash = (alphaHash ^ pixels[index + 3]) * 1099511628211ull;
            greenHash = (greenHash ^ pixels[index + 1]) * 1099511628211ull;
        }
        TEXTURE_CHECK(alphaHash == item.alphaHash);
        // [GameCSS] gamecommon.css:958-959 _4wayMaskChannelSelect；[GameMaterial] uimaterialparameters.xml:2：
        // 四向遮罩只采样绿色通道，因此该图单独锁定绿色指纹，避免换编码时悄悄改变噪点形状。
        // [GameCSS] gamecommon.css:958-959 _4wayMaskChannelSelect; [GameMaterial] uimaterialparameters.xml:2:
        // the four-way mask samples only green, so this atlas pins a green-only fingerprint against silent noise drift.
        if (item.id == IDR_TEX_MATERIAL_NOISE_COMMON) TEXTURE_CHECK(greenHash == 0x25b0651f377a4105ull);
    }
    // 图片负载上限沿用 6.5 MiB：当前 WebP 素材约 3.1 MB，为后续素材维护保留余量并防止体积回退。
    // Keep the 6.5 MiB image payload cap: the WebP assets are about 3.1 MB today, leaving room for maintenance while preventing size regressions.
    TEXTURE_CHECK(totalBytes < 13ull * 1024 * 1024 / 2);
    std::printf("[PASS] TestEmbeddedTextureIntegrity (21 webp textures, dimensions, alpha & material green, %llu bytes)\n", totalBytes);
#undef TEXTURE_CHECK
    return 0;
}
