// 覆盖层图集资源加载与绘制：用 WIC 把 PNG 资源解码为 D2D 位图，并提供图集区域、平铺、染色与进度条绘制
// Overlay atlas loading and drawing: decode PNG resources to D2D bitmaps via WIC, plus atlas-region, tiled, tinted and gauge drawing
#include "cmm_overlay_assets.h"
#include "../resources/cmm_resource_ids.h"
#include "../core/cmm_log.h"
#include "../core/cmm_com_release.h"
#include "ui/cmm_ui_texture.h"
#include "ui/cmm_ui_mask_gradient.h"
#include "ui/cmm_ui_native_opacity.h"

#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace cmm {

namespace {
// 图集资源 ID 表：顺序必须与 AtlasId 枚举一一对应，加载与运行时合成共用同一份表。
// Atlas resource table: the order must match the AtlasId enum one to one, shared by loading and runtime composition.
constexpr int kAtlasResourceIds[] = {
    IDR_TEX_COMMON_BG_00,
    IDR_TEX_KEYGUIDE_00,
    IDR_TEX_KEYGUIDE_01,
    IDR_TEX_ICON_COMMON_00,
    IDR_TEX_ITEMSLOT_00,
    IDR_TEX_PATTERN_00,
    IDR_TEX_MAINMENU_DIMMED,
    IDR_TEX_CURSOR_DEFAULT,
    IDR_TEX_COMMON_00,
    IDR_TEX_NOISE_DARK,
    IDR_TEX_NOISE_GAUGEBACK,
    IDR_TEX_DIAG_BAND,
    IDR_TEX_FUNCTION_ICONS,
    IDR_TEX_ITEMQUICKSLOT_03,
    IDR_TEX_ABOUT_ICON,
    IDR_TEX_KNOWLEDGE_INK_MASK,
    IDR_TEX_KNOWLEDGE_CHARACTER_BG,
    IDR_TEX_TOOLTIP_DECOLINE,
    IDR_TEX_ITEMQUICKSLOT_WASH,
    IDR_TEX_KEYBOARD_ICONS,
    IDR_TEX_INTERACTION_00
};
constexpr std::size_t kAtlasResourceIdCount = sizeof(kAtlasResourceIds) / sizeof(kAtlasResourceIds[0]);

// 取图集对应的内嵌资源 ID
// Look up the embedded resource ID of an atlas
int AtlasResourceId(AtlasId id) {
    const auto index = static_cast<std::size_t>(id);
    return index < kAtlasResourceIdCount ? kAtlasResourceIds[index] : 0;
}

// 已解码的预乘 BGRA WebP 图集缓存：跨渲染目标重建保留，避免重绑时重复 CPU 解码
// Decoded premultiplied-BGRA WebP atlas cache: retained across render-target rebuilds to avoid repeated CPU decoding on rebinds
struct DecodedWebpCache {
    std::mutex mutex;
    std::unordered_map<int, ui::UiTexturePixels> atlases;
};

DecodedWebpCache& WebpCache() {
    static auto* cache = new DecodedWebpCache;
    return *cache;
}

bool DecodeAndCacheWebpResource(HMODULE mod, int resourceId, ui::UiTexturePixels* outPixels) {
    {
        auto& cache = WebpCache();
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (const auto it = cache.atlases.find(resourceId); it != cache.atlases.end()) {
            if (outPixels) *outPixels = it->second;
            return true;
        }
    }
    const HRSRC hRes = FindResourceW(mod, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!hRes) return false;
    const HGLOBAL hLoaded = LoadResource(mod, hRes);
    if (!hLoaded) return false;
    const DWORD size = SizeofResource(mod, hRes);
    const void* pData = LockResource(hLoaded);
    if (!pData || size == 0 || !ui::IsWebpImage(pData, size)) return false;
    ui::UiTexturePixels decoded;
    if (!ui::DecodeWebpBgra(pData, size, decoded.width, decoded.height, decoded.bgra) ||
        !decoded.width || !decoded.height) {
        return false;
    }
    ui::PremultiplyBgra(decoded.bgra);
    {
        auto& cache = WebpCache();
        std::lock_guard<std::mutex> lock(cache.mutex);
        cache.atlases.try_emplace(resourceId, decoded);
    }
    if (outPixels) *outPixels = std::move(decoded);
    return true;
}
}

// 单例访问
// Singleton accessor
OverlayAssets& OverlayAssets::Instance() {
    static auto* s_instance = new OverlayAssets;
    return *s_instance;
}

// 在后台线程预先解码全部内嵌 WebP 图集，避免首次打开或重绑时在 Present 线程解码
// Pre-decode all embedded WebP atlases on a background thread so first open or rebinds never decode on the Present thread
void OverlayAssets::PrewarmWebpResources(HMODULE module) {
    HMODULE mod = module;
    if (!mod) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&OverlayAssets::Instance),
            &mod
        );
    }
    if (!mod) return;
    for (int resourceId : kAtlasResourceIds) {
        (void)DecodeAndCacheWebpResource(mod, resourceId, nullptr);
    }
}

// 从模块 RCDATA 资源加载图片并解码为 D2D 位图（WIC 管线：内存流、解码器、32bppPBGRA 转换、D2D 位图）
// Load an image from a module RCDATA resource and decode it to a D2D bitmap (WIC pipeline: memory stream, decoder, 32bppPBGRA convert, D2D bitmap)
ID2D1Bitmap* OverlayAssets::LoadBitmapFromResource(ID2D1RenderTarget* dc, HMODULE module, int resourceId) {
    if (!dc) {
        LogWarn("LoadBitmapFromResource: dc is null");
        return nullptr;
    }
    if (!m_wicFactory) {
        LogWarn("LoadBitmapFromResource: m_wicFactory is null");
        return nullptr;
    }

    HMODULE mod = module;
    // 未显式传入模块时，解析出包含本代码的模块（UNCHANGED_REFCOUNT 不增加引用计数）
    // When no module is passed, resolve the module containing this code (UNCHANGED_REFCOUNT does not AddRef)
    if (!mod) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&OverlayAssets::Instance),
            &mod
        );
    }

    // 在模块中查找 RCDATA 资源
    // Find the RCDATA resource inside the module
    const HRSRC hRes = FindResourceW(mod, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!hRes) {
        LogWarn("FindResourceW failed for resource %d (mod=0x%p, err=%lu)", resourceId, mod, GetLastError());
        return nullptr;
    }

    // 加载资源到内存
    // Load the resource into memory
    const HGLOBAL hLoaded = LoadResource(mod, hRes);
    if (!hLoaded) {
        LogWarn("LoadResource failed for resource %d (err=%lu)", resourceId, GetLastError());
        return nullptr;
    }

    // 取资源大小与锁定后的数据指针
    // Get the resource size and the locked data pointer
    const DWORD size = SizeofResource(mod, hRes);
    const void* pData = LockResource(hLoaded);
    if (!pData || size == 0) {
        LogWarn("LockResource failed or size=0 for resource %d (size=%lu)", resourceId, size);
        return nullptr;
    }

    // 内嵌素材为 WebP（WIC 不识该格式），优先复用预解码缓存，未命中时由 libwebp 解成预乘 BGRA 并缓存。
    // Embedded assets are WebP (WIC cannot read it): reuse the pre-decoded cache when available, otherwise decode with libwebp into premultiplied BGRA and cache it.
    if (ui::IsWebpImage(pData, size)) {
        ui::UiTexturePixels cached;
        if (!DecodeAndCacheWebpResource(mod, resourceId, &cached) || !cached.width || !cached.height) {
            LogWarn("WebP decode failed for resource %d", resourceId);
            return nullptr;
        }
        const auto props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ID2D1Bitmap* bitmap = nullptr;
        const HRESULT webpResult = dc->CreateBitmap(D2D1::SizeU(cached.width, cached.height),
                                                    cached.bgra.data(), cached.width * 4, props, &bitmap);
        if (FAILED(webpResult) || !bitmap) {
            LogWarn("CreateBitmap from WebP failed: 0x%08X", webpResult);
            return nullptr;
        }
        LogInfo("Loaded atlas resource %d successfully (%ux%u, webp)", resourceId, cached.width, cached.height);
        return bitmap;
    }

    // 用 WIC 内存流包装资源字节
    // Wrap the resource bytes in a WIC memory stream
    IWICStream* stream = nullptr;
    HRESULT hr = m_wicFactory->CreateStream(&stream);
    if (FAILED(hr) || !stream) {
        LogWarn("CreateStream failed: 0x%08X", hr);
        return nullptr;
    }

    hr = stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<void*>(pData)), size);
    if (FAILED(hr)) {
        LogWarn("InitializeFromMemory failed: 0x%08X", hr);
        SafeRelease(&stream);
        return nullptr;
    }

    // 从流创建位图解码器
    // Create a bitmap decoder from the stream
    IWICBitmapDecoder* decoder = nullptr;
    hr = m_wicFactory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    SafeRelease(&stream);
    if (FAILED(hr) || !decoder) {
        LogWarn("CreateDecoderFromStream failed: 0x%08X", hr);
        return nullptr;
    }

    // 取第 0 帧（PNG 只有一帧）
    // Get frame 0 (a PNG has a single frame)
    IWICBitmapFrameDecode* frame = nullptr;
    hr = decoder->GetFrame(0, &frame);
    SafeRelease(&decoder);
    if (FAILED(hr) || !frame) {
        LogWarn("GetFrame failed: 0x%08X", hr);
        return nullptr;
    }

    // 创建格式转换器，统一转成 D2D 要求的预乘 alpha 格式
    // Create a format converter to the premultiplied-alpha format D2D requires
    IWICFormatConverter* converter = nullptr;
    hr = m_wicFactory->CreateFormatConverter(&converter);
    if (FAILED(hr) || !converter) {
        LogWarn("CreateFormatConverter failed: 0x%08X", hr);
        SafeRelease(&frame);
        return nullptr;
    }

    // 转换为 32bppPBGRA（D2D 位图要求的预乘格式）
    // Convert to 32bppPBGRA (the premultiplied format D2D bitmaps require)
    hr = converter->Initialize(
        frame,
        GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,
        nullptr,
        0.0f,
        WICBitmapPaletteTypeCustom
    );
    SafeRelease(&frame);
    if (FAILED(hr)) {
        LogWarn("converter Initialize failed: 0x%08X", hr);
        SafeRelease(&converter);
        return nullptr;
    }

    // 由 WIC 位图创建 D2D 位图
    // Create the D2D bitmap from the WIC bitmap
    ID2D1Bitmap* bitmap = nullptr;
    hr = dc->CreateBitmapFromWicBitmap(converter, nullptr, &bitmap);
    SafeRelease(&converter);
    if (FAILED(hr) || !bitmap) {
        LogWarn("CreateBitmapFromWicBitmap failed: 0x%08X", hr);
        return nullptr;
    }

    LogInfo("Loaded atlas resource %d successfully (%ux%u)", resourceId, bitmap->GetPixelSize().width, bitmap->GetPixelSize().height);
    return bitmap;
}

// 加载全部图集位图与预裁剪平铺画刷
// Load all atlas bitmaps and pre-cropped tile brushes
bool OverlayAssets::LoadResources(ID2D1RenderTarget* dc, HMODULE module) {
    if (!dc) return false;

    // 若当前渲染目标下的资源已加载过，直接返回避免重复解码
    // If resources are already loaded on the same render target, return immediately to avoid re-decoding
    if (m_initialized && m_loadedDc == dc) {
        return true;
    }

    // 渲染目标切换时先释放旧资源
    // Release previous resources when switching render targets
    ReleaseResources();

    // 首次调用时创建 WIC 工厂
    // Create the WIC factory on first use
    if (!m_wicFactory) {
        HRESULT hr = CoCreateInstance(
            CLSID_WICImagingFactory,
            nullptr,
            CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&m_wicFactory)
        );
        if (FAILED(hr) || !m_wicFactory) {
            LogWarn("CoCreateInstance WICImagingFactory failed: 0x%08X", hr);
            return false;
        }
    }

    HMODULE mod = module;
    // 未显式传入模块时，解析出包含本代码的模块
    // When no module is passed, resolve the module containing this code
    if (!mod) {
        GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&OverlayAssets::Instance),
            &mod
        );
    }

    m_resourceModule = mod;

    // 图集资源 ID 顺序必须与 AtlasId 枚举一致（下方 static_assert 校验）。
    // Atlas resource IDs must match the AtlasId enum order (checked by the static_assert below).
    const int* resIds = kAtlasResourceIds;

    // 编译期校验：资源数组数量与 AtlasId::Count 一致
    // Compile-time check: resource array size matches AtlasId::Count
    static_assert(kAtlasResourceIdCount == static_cast<std::size_t>(AtlasId::Count));

    // 依次解码每个图集位图
    // Decode each atlas bitmap in turn
    for (std::size_t i = 0; i < m_atlases.size(); ++i) {
        m_atlases[i] = LoadBitmapFromResource(dc, mod, resIds[i]);
        if (!m_atlases[i]) {
            LogWarn("Failed to load atlas index %zu (res %d)", i, resIds[i]);
        }
    }

    // 预裁剪平铺小图块（噪点 / 斜纹 / 预乘材质），供 DrawTiled 使用
    // Pre-crop tiled tile bitmaps (noise / diagonal / premultiplied materials) for DrawTiled
    // 前 3 个：原样平铺（1 CSS px = 1 纹理 px）
    // First 3: tiled 1:1 (1 CSS px = 1 texture px)
    // 后 3 个：预乘 tile（CPU multiply），256 噪点在 CSS 中平铺 128px（.common-decoline-noise 128px），故 scale 0.5
    // Last 3: premultiplied tiles (CPU-side multiply); the 256px noise is tiled at 128px in CSS (.common-decoline-noise 128px), hence scale 0.5
    // 平铺槽位顺序：与 DrawTiled 内的 slot 映射一一对应
    // Tile slot order: matches the slot mapping inside DrawTiled one to one
    const SpriteId tileIds[kTileSlotCount] = {
        SpriteId::Pattern_Noise01,
        SpriteId::Pattern_Diagonal01Alpha,
        SpriteId::Pattern_Diagonal02,
        SpriteId::Tile_Noise_Dark,
        SpriteId::Tile_Noise_GaugeBack,
        SpriteId::Tile_Band_Diag,
        SpriteId::Pattern_Diagonal06,
        SpriteId::Pattern_Noise02Alpha
    };
    // 严格对齐 CSS background-size：
    // Strictly match the CSS background-size values:
    // - Pattern_Diagonal01Alpha (60px 源图): itemlist.css:40 background-size: 30px 30px (scale 0.5), tint #f1e9da
    // - Pattern_Diagonal01Alpha (60px source): [GameCSS] itemlist.css:40 background-size: 30px 30px (scale 0.5), tint #f1e9da
    // - Pattern_Diagonal02 (60px 源图): itemlist.css:30 background-size: 64px 64px (scale 64/60), tint #f9d598
    // - Pattern_Diagonal02 (60px source): [GameCSS] itemlist.css:30 background-size: 64px 64px (scale 64/60), tint #f9d598
    // - Tile_Noise_Dark / GaugeBack (256px 源图): 128px (scale 0.5)
    // - Tile_Noise_Dark / GaugeBack (256px source): [GameCSS] CSS tile 128px (scale 0.5)
    // - Tile_Band_Diag (60px 源图): settingsview.css:77 background-size: 60px 60px (scale 1.0)
    // - Tile_Band_Diag (60px source): [GameCSS] settingsview.css:77 background-size: 60px 60px (scale 1.0)
    // - Pattern_Diagonal06 (64px 源图): knowledgepanel2.css:174 background-size: 30px 30px (scale 30/64)
    // - Pattern_Diagonal06 (64px source): [GameCSS] knowledgepanel2.css:174 background-size: 30px 30px (scale 30/64)
    // - Pattern_Noise02Alpha (128px 源图): cdcommon.css:46 background-size: 128px 128px (scale 1.0)
    // - Pattern_Noise02Alpha (128px source): [GameCSS] cdcommon.css:46 background-size: 128px 128px (scale 1.0)
    // 各平铺的缩放系数，与上方 CSS background-size 一一对应
    // Per-tile scale factors, one-to-one with the CSS background-size values above
    // [GameCSS] cdcommon.css:9 #MainMenuDimmed 未指定 background-size，cd_common_pattern_noise_01 以原始 256px (scale 1.0) 平铺
    // [GameCSS] cdcommon.css:9 #MainMenuDimmed omits background-size, so cd_common_pattern_noise_01 tiles at native 256px (scale 1.0)
    const float tileScales[kTileSlotCount] = { 1.0f, 0.5f, 64.0f / 60.0f, 1.0f, 0.5f, 1.0f, 30.0f / 64.0f, 1.0f };
    // 逐个生成平铺位图并创建对应的位图画刷
    // Generate each tile bitmap and create its bitmap brush
    for (std::size_t i = 0; i < kTileSlotCount; ++i) {
        const SpriteInfo info = GetSpriteInfo(tileIds[i]);
        // 斜纹图案按 CSS 主题色染色（正片叠底效果）
        // Diagonal patterns are tinted with the CSS theme color (multiply-blend look)
        if (tileIds[i] == SpriteId::Pattern_Diagonal01Alpha) {
            m_tiles[i] = CreateTintedTileBitmap(dc, info.atlas, info.rect,
                                                D2D1::ColorF(241.0f / 255.0f, 233.0f / 255.0f, 218.0f / 255.0f, 1.0f)); // #f1e9da
        } else if (tileIds[i] == SpriteId::Pattern_Diagonal02) {
            m_tiles[i] = CreateTintedTileBitmap(dc, info.atlas, info.rect,
                                                D2D1::ColorF(249.0f / 255.0f, 213.0f / 255.0f, 152.0f / 255.0f, 1.0f)); // #f9d598
        } else if (tileIds[i] == SpriteId::Pattern_Noise02Alpha) {
            // [GameCSS] cdcommon.css:46 .common-decoline-noise：噪点乘 #f6f0f0，再由调用方按 5% 透明度铺放。
            // [GameCSS] cdcommon.css:46 .common-decoline-noise: multiply the noise by #f6f0f0 and let callers draw it at 5% opacity.
            m_tiles[i] = CreateTintedTileBitmap(dc, info.atlas, info.rect,
                                                D2D1::ColorF(246.0f / 255.0f, 240.0f / 255.0f, 240.0f / 255.0f, 1.0f)); // #f6f0f0
        } else if (tileIds[i] == SpriteId::Pattern_Diagonal06) {
            // [GameCSS] knowledgepanel2.css:174 #KnowledgeInfoDiscriptionText：斜纹 multiply 到 #413e3d 底色，得到不透明牌面。
            // [GameCSS] knowledgepanel2.css:174 #KnowledgeInfoDiscriptionText: multiply the diagonal into #413e3d for an opaque plaque.
            m_tiles[i] = CreateBaseTileBitmap(dc, info.atlas, info.rect,
                                              D2D1::ColorF(65.0f / 255.0f, 62.0f / 255.0f, 61.0f / 255.0f, 1.0f)); // #413e3d
        } else {
            // 其余平铺原样裁剪，不做染色
            // Other tiles are cropped as-is, without tinting
            m_tiles[i] = CreateTileBitmap(dc, info.atlas, info.rect);
        }
        if (m_tiles[i]) {
            m_tileBrushes[i] = nullptr;
            dc->CreateBitmapBrush(m_tiles[i], &m_tileBrushes[i]);
            if (m_tileBrushes[i]) {
                // 画刷使用 WRAP 环绕平铺加线性插值
                // Brush: WRAP extend mode for tiling plus linear interpolation
                m_tileBrushes[i]->SetExtendModeX(D2D1_EXTEND_MODE_WRAP);
                m_tileBrushes[i]->SetExtendModeY(D2D1_EXTEND_MODE_WRAP);
                m_tileBrushes[i]->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                // scale 不为 1 时，通过画刷变换实现 background-size 缩放
                // When scale != 1, apply the background-size scale through the brush transform
                if (i < std::size(tileScales) && tileScales[i] != 1.0f) {
                    m_tileBrushes[i]->SetTransform(D2D1::Matrix3x2F::Scale(tileScales[i], tileScales[i]));
                }
            }
        }
    }

    // [GameCSS] knowledgepanel2.css:163,188、templatecommon.css:587-589：知识弹窗的水墨底、圆噪点与装饰线，按 CSS 的 mask 与 multiply 规则预合成。
    // [GameCSS] knowledgepanel2.css:163,188, templatecommon.css:587-589: ink plate, noise circle and deco lines of the knowledge popup, composed from the CSS mask and multiply rules.
    {
        const D2D1_COLOR_F inkBase = D2D1::ColorF(212.0f / 255.0f, 212.0f / 255.0f, 212.0f / 255.0f, 1.0f); // #d4d4d4
        const D2D1_COLOR_F lineTint = D2D1::ColorF(246.0f / 255.0f, 240.0f / 255.0f, 240.0f / 255.0f, 1.0f); // #f6f0f0
        const SpriteInfo characterBg = GetSpriteInfo(SpriteId::KnowledgeCharacterBg);
        const SpriteInfo inkMask = GetSpriteInfo(SpriteId::KnowledgeInkMask);
        const SpriteInfo decoline = GetSpriteInfo(SpriteId::TooltipDecolineMask);
        const SpriteInfo noise02 = GetSpriteInfo(SpriteId::Pattern_Noise02);
        const SpriteInfo noise02Alpha = GetSpriteInfo(SpriteId::Pattern_Noise02Alpha);
        m_knowledgeInkPlate = CreateMaskedMaterial(dc, characterBg, false, &inkMask, 1.0f, &inkBase,
                                                   0.0f, 0.0f, 330u, 330u);
        m_knowledgeNoiseCircle = CreateMaskedMaterial(dc, noise02, true, &decoline, 0.1f, nullptr,
                                                       0.0f, 0.0f, 318u, 318u);
        m_knowledgeDecoLineHorizontal = CreateMaskedMaterial(dc, noise02Alpha, true, nullptr, 0.05f, &lineTint,
                                                              100.0f, 0.0f, 350u, 1u);
        m_knowledgeDecoLineVertical = CreateMaskedMaterial(dc, noise02Alpha, true, nullptr, 0.05f, &lineTint,
                                                            0.0f, 50.0f, 1u, 300u);
        // [GameCSS] knowledgepanel2.css:192 无图变体的竖线只有 180px 高，渐隐宽度仍是 50px。
        // [GameCSS] knowledgepanel2.css:192 the image-less vertical line is 180px tall while the fade stays 50px.
        m_knowledgeDecoLineVerticalShort = CreateMaskedMaterial(dc, noise02Alpha, true, nullptr, 0.05f, &lineTint,
                                                                0.0f, 50.0f, 1u, 180u);
    }

    // [GameCSS] itemquickslotview2.css:474-477 .radial-cursor-line/center/tip.cpp-enter-slot：#c0a778 正片叠底的指针四件套。
    // [GameCSS] itemquickslotview2.css:474-477 .radial-cursor-line/center/tip.cpp-enter-slot: the four pointer parts multiplied by #c0a778.
    {
        const D2D1_COLOR_F cursorTint = D2D1::ColorF(192.0f / 255.0f, 167.0f / 255.0f, 120.0f / 255.0f, 1.0f);
        m_radialCursorLine = CreateSpriteMultiplyBitmap(dc, SpriteId::Common00_QuickslotCursorLine, cursorTint);
        m_radialCursorPoint = CreateSpriteMultiplyBitmap(dc, SpriteId::Common00_QuickslotCursorPoint, cursorTint);
        m_radialCursorTip = CreateSpriteMultiplyBitmap(dc, SpriteId::Common00_QuickslotCursorTip, cursorTint);
        m_radialCursorArrow = CreateSpriteMultiplyBitmap(dc, SpriteId::Common00_QuickslotCursorArrow, cursorTint);
    }

    // 预生成页签激活半圆斜纹暖金平铺画刷（tabbar.css: diagonal_01_alpha × #ffe7c4, background-size 35px）
    // Pre-generate the warm-gold diagonal tiled brush for the active-tab half-circle glow ([GameCSS] tabbar.css: diagonal_01_alpha × #ffe7c4, background-size 35px)
    {
        const SpriteInfo dinfo = GetSpriteInfo(SpriteId::Pattern_Diagonal01Alpha);
        m_tabGlowTile = CreateTintedTileBitmap(dc, dinfo.atlas, dinfo.rect,
                                               D2D1::ColorF(1.0f, 231.0f / 255.0f, 196.0f / 255.0f, 1.0f));
        if (m_tabGlowTile) {
            dc->CreateBitmapBrush(m_tabGlowTile, &m_tabGlowBrush);
            if (m_tabGlowBrush) {
                m_tabGlowBrush->SetExtendModeX(D2D1_EXTEND_MODE_WRAP);
                m_tabGlowBrush->SetExtendModeY(D2D1_EXTEND_MODE_WRAP);
                m_tabGlowBrush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                // 按 CSS background-size 35px 计算画刷缩放
                // Compute the brush scale from the CSS background-size of 35px
                const float sc = 35.0f / std::max(1.0f, dinfo.rect.right - dinfo.rect.left);
                m_tabGlowBrush->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc));
            }
        }
    }

    // [GameCSS] gamecommon.css:949-960：专用 material_noise_common 纹理内嵌于模块，初始化四向金边缓存。
    // [GameCSS] gamecommon.css:949-960: embed the dedicated material_noise_common texture and initialize the four-way border cache.
    if (!m_fourWayBorder.Initialize(m_wicFactory, mod, IDR_TEX_MATERIAL_NOISE_COMMON)) {
        LogWarn("Failed to initialize native four-way material noise");
    }

    // [GameCSS] cdcommon.css:75,78：滑块使用 noise_00 原始 100px 平铺及 #f6f0f0 multiply，不能用 noise_01 阈值替代。
    // [GameCSS] cdcommon.css:75,78: thumbs use native 100px noise_00 tiles multiplied by #f6f0f0, without a noise_01 threshold substitute.
    m_scrollThumbTile = CreateTintedTileBitmap(dc, AtlasId::Pattern00, GetSpriteInfo(SpriteId::Pattern_Noise00).rect,
        D2D1::ColorF(246.0f / 255.0f, 240.0f / 255.0f, 240.0f / 255.0f, 1.0f));
    if (m_scrollThumbTile && SUCCEEDED(dc->CreateBitmapBrush(m_scrollThumbTile, &m_scrollThumbBrush))) {
        m_scrollThumbBrush->SetExtendModeX(D2D1_EXTEND_MODE_WRAP);
        m_scrollThumbBrush->SetExtendModeY(D2D1_EXTEND_MODE_WRAP);
        m_scrollThumbBrush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }

    // 保留现有背景颗粒资源；金边及滚动条不再从该经验映射生成。
    // Retain the existing backdrop grain resource; borders and scrollbars no longer use this empirical mapping.
    {
        const SpriteInfo ninfo = GetSpriteInfo(SpriteId::Pattern_Noise01);
        const int nw = static_cast<int>(ninfo.rect.right - ninfo.rect.left);
        const int nh = static_cast<int>(ninfo.rect.bottom - ninfo.rect.top);
        std::vector<std::uint8_t> noiseBg;
        if (nw > 0 && nh > 0 && mod) {
            if (HRSRC hRes = FindResourceW(mod, MAKEINTRESOURCEW(IDR_TEX_PATTERN_00), RT_RCDATA)) {
                const DWORD sz = SizeofResource(mod, hRes);
                HGLOBAL hLoaded = LoadResource(mod, hRes);
                const void* pData = hLoaded ? LockResource(hLoaded) : nullptr;
                IWICStream* stream = nullptr;
                IWICBitmapDecoder* decoder = nullptr;
                IWICBitmapFrameDecode* frame = nullptr;
                IWICFormatConverter* conv = nullptr;
                if (pData && sz > 0 &&
                    SUCCEEDED(m_wicFactory->CreateStream(&stream)) && stream &&
                    SUCCEEDED(stream->InitializeFromMemory(reinterpret_cast<BYTE*>(const_cast<void*>(pData)), sz)) &&
                    SUCCEEDED(m_wicFactory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) && decoder &&
                    SUCCEEDED(decoder->GetFrame(0, &frame)) && frame &&
                    SUCCEEDED(m_wicFactory->CreateFormatConverter(&conv)) && conv &&
                    SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0f, WICBitmapPaletteTypeCustom))) {
                    noiseBg.resize(static_cast<std::size_t>(nw) * static_cast<std::size_t>(nh) * 4u);
                    WICRect wr{ static_cast<INT>(ninfo.rect.left), static_cast<INT>(ninfo.rect.top), nw, nh };
                    if (FAILED(conv->CopyPixels(&wr, static_cast<UINT>(nw * 4), static_cast<UINT>(noiseBg.size()), noiseBg.data()))) {
                        noiseBg.clear();
                    }
                }
                SafeRelease(&conv);
                SafeRelease(&frame);
                SafeRelease(&decoder);
                SafeRelease(&stream);
            }
        }

        if (!noiseBg.empty()) {
            const UINT stride = static_cast<UINT>(nw * 4);
            const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
                D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));

            // 3) 真实噪点颗粒层：RGB 亮度转预乘 alpha 颗粒
            // 3) True noise grain pass: green-channel luminance mapped to premultiplied alpha grain
            std::vector<std::uint8_t> grainPx(noiseBg.size());

            for (std::size_t p = 0; p < noiseBg.size(); p += 4) {
                const float g = static_cast<float>(noiseBg[p + 1]) / 255.0f;
                const float n = std::clamp((g - 0.62f) / 0.34f, 0.0f, 1.0f);

                const std::uint8_t gn = static_cast<std::uint8_t>(std::lround(255.0f * n));
                grainPx[p + 0] = gn;
                grainPx[p + 1] = gn;
                grainPx[p + 2] = gn;
                grainPx[p + 3] = gn;
            }

            if (SUCCEEDED(dc->CreateBitmap(D2D1::SizeU(nw, nh), grainPx.data(), stride, props, &m_noiseGrainTile)) && m_noiseGrainTile) {
                dc->CreateBitmapBrush(m_noiseGrainTile, &m_noiseGrainBrush);
                if (m_noiseGrainBrush) {
                    m_noiseGrainBrush->SetExtendModeX(D2D1_EXTEND_MODE_WRAP);
                    m_noiseGrainBrush->SetExtendModeY(D2D1_EXTEND_MODE_WRAP);
                    m_noiseGrainBrush->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
                }
            }
        }
    }

    // [GameXML] cd_common_bg_00.xml:18-19、cd_common_pattern_00.xml:9,18,20、cd_hud_itemquickslot_03.xml:11：只在初始化解码。
    // [GameXML] cd_common_bg_00.xml:18-19, cd_common_pattern_00.xml:9,18,20, cd_hud_itemquickslot_03.xml:11: decode only during initialization.
    const auto half = GetSpriteInfo(SpriteId::CommonBg_CircleHalf01).rect;
    const auto diagonal = GetSpriteInfo(SpriteId::Pattern_Diagonal01Alpha).rect;
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_COMMON_BG_00, {513, 914, 128, 64}, m_nativeGlowPixels[0]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_PATTERN_00, {756, 197, 64, 64}, m_nativeGlowPixels[1]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_COMMON_BG_00,
        {int(half.left), int(half.top), int(half.right-half.left), int(half.bottom-half.top)}, m_nativeGlowPixels[2]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_PATTERN_00, {756, 131, 64, 64}, m_nativeGlowPixels[3]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_PATTERN_00,
        {int(diagonal.left), int(diagonal.top), int(diagonal.right-diagonal.left), int(diagonal.bottom-diagonal.top)}, m_nativeGlowPixels[4]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_ITEMQUICKSLOT_03, {815, 693, 200, 200}, m_nativeGlowPixels[5]);
    // [GameCSS] cdcommon.css:46 common-decoline-noise；[GameXML] cd_common_pattern_00.xml:40：noise_02_alpha 按原始 128px 平铺。
    // [GameCSS] cdcommon.css:46 common-decoline-noise; [GameXML] cd_common_pattern_00.xml:40: tile noise_02_alpha at its native 128px size.
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_PATTERN_00, {756, 1, 128, 128}, m_nativeGlowPixels[6]);
    // [GameXML] cd_common_pattern_00.xml:5,38；[GameCSS] templatecommon.css:2856、cdcommon.css:54：原始噪声与圆点纹理。
    // [GameXML] cd_common_pattern_00.xml:5,38; [GameCSS] templatecommon.css:2856, cdcommon.css:54: original noise and circle-dot textures.
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{1,1,256,256},m_nativeGlowPixels[7]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{105,1016,36,6},m_nativeGlowPixels[8]);
    // [GameHTML] settingsview.html:55,59,66,69；[GameCSS] templatecommon.css:1535：三层共用真实墨纹，斜纹保留源 RGB。
    // [GameHTML] settingsview.html:55,59,66,69; [GameCSS] templatecommon.css:1535: all three layers use the real ink texture, retaining diagonal source RGB.
    // [GameTexture] texture/cd_itemslot_00.xml:2 为 1,162,1000,102；texture/cd_common_pattern_00.xml:17 为 818,379,60,60。
    // [GameTexture] texture/cd_itemslot_00.xml:2 is 1,162,1000,102; texture/cd_common_pattern_00.xml:17 is 818,379,60,60.
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_ITEMSLOT_00,{1,162,1000,102},m_nativeGlowPixels[9]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{818,379,60,60},m_nativeGlowPixels[10]);
    // [GameXML] cd_common_pattern_00.xml:6,8 与 cd_common_00.xml:42：短 Toast 的两层斜纹和拉伸遮罩。
    // [GameXML] cd_common_pattern_00.xml:6,8 and cd_common_00.xml:42: two short Toast patterns and stretched mask.
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{822,131,60,60},m_nativeGlowPixels[11]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{886,103,64,64},m_nativeGlowPixels[12]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_COMMON_00,{1,204,430,60},m_nativeGlowPixels[13]);
    // [GameXML] cd_ink_bg_03.xml:2：保留标签原始 RGBA，在绘制时乘 #1c1c1c。
    // [GameXML] cd_ink_bg_03.xml:2: retain the label's original RGBA and multiply by #1c1c1c when drawing.
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_TOAST_INK_LABEL,{0,0,500,106},m_nativeGlowPixels[14]);
    // [GameXML] cd_common_bg_00.xml:17：事件半圆渐隐底；Toast 不提供图标，不加载图标素材。
    // [GameXML] cd_common_bg_00.xml:17: event half-circle backdrop; Toasts offer no icon, so no icon asset is loaded.
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_COMMON_BG_00,{257,257,254,254},m_nativeGlowPixels[15]);
    // [GameXML] cd_common_pattern_00.xml:26,27,34,35：事件横竖装饰线，保留原始 RGBA。
    // [GameXML] cd_common_pattern_00.xml:26,27,34,35: event horizontal and vertical rules, retaining original RGBA.
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{53,1020,50,1},m_nativeGlowPixels[16]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{1,1016,100,2},m_nativeGlowPixels[17]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{1018,1,1,50},m_nativeGlowPixels[18]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{1010,1,2,100},m_nativeGlowPixels[19]);
    // [GameXML] cd_image_common.xml:115、cd_common_bg_00.xml:4、cd_common_pattern_00.xml:4,39：轮盘暗角与标题的原始遮罩和噪点。
    // [GameXML] cd_image_common.xml:115, cd_common_bg_00.xml:4, cd_common_pattern_00.xml:4,39: original masks and noise for the wheel vignette and header.
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_MAINMENU_DIMMED,{0,0,256,256},m_nativeGlowPixels[20]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_COMMON_BG_00,{1,769,254,254},m_nativeGlowPixels[21]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{1,775,500,87},m_nativeGlowPixels[22]);
    ui::ReadUiTextureCrop(m_wicFactory,mod,IDR_TEX_PATTERN_00,{435,864,128,128},m_nativeGlowPixels[23]);
    // [GameXML] texture/cd_uitexture_interaction_00.xml:1-6：读取普通与按下态的原始底板。
    // [GameXML] texture/cd_uitexture_interaction_00.xml:1-6: read the original normal and pressed plates.
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_INTERACTION_00, {150, 863, 63, 77}, m_interactionBubbleSides[0]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_INTERACTION_00, {150, 942, 63, 77}, m_interactionBubbleSides[1]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_INTERACTION_00, {1, 863, 147, 77}, m_interactionBubbleCenter);
    // [GameXML] texture/cd_uitexture_interaction_00.xml:4,6：按下状态两侧使用独立的 04 与 06 原始底板。
    // [GameXML] texture/cd_uitexture_interaction_00.xml:4,6: pressed state uses the separate original 04 and 06 side layers.
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_INTERACTION_00, {215, 863, 63, 77}, m_interactionBubbleTriggerSides[0]);
    ui::ReadUiTextureCrop(m_wicFactory, mod, IDR_TEX_INTERACTION_00, {215, 942, 63, 77}, m_interactionBubbleTriggerSides[1]);
    // [GameCSS] templatecommon.css:355-356,358,360：普通、聚焦与触发底板分别使用 #1f1f1f、#e3e3e3、#f4f4f4，中央底板透明度为 0.5。
    // [GameCSS] templatecommon.css:355-356,358,360: normal, focused and triggered plates use #1f1f1f, #e3e3e3 and #f4f4f4; the center plate has opacity 0.5.
    const D2D1_COLOR_F bubbleColors[3] = {
        D2D1::ColorF(31.0f / 255.0f, 31.0f / 255.0f, 31.0f / 255.0f, 1.0f),
        D2D1::ColorF(227.0f / 255.0f, 227.0f / 255.0f, 227.0f / 255.0f, 1.0f),
        D2D1::ColorF(244.0f / 255.0f, 244.0f / 255.0f, 244.0f / 255.0f, 1.0f),
    };
    // [GameCSS] templatecommon.css:360-364：中央为 46×27，两侧各为 35px 宽，图标为 27×27。
    // [GameCSS] templatecommon.css:360-364: the center is 46×27, both sides are 35px wide and icons are 27×27.
    ui::UiTexturePixels fitted[3];
    ui::UiTexturePixels triggerFitted[2];
    // [GameHTML] keyguide.thtml:585-593：触发效果中央层 opacity: 0，只保留另一对两端底板。
    // [GameHTML] keyguide.thtml:585-593: the trigger center has opacity 0 and retains only its separate side pair.
    for (int layer = 0; layer < 2; ++layer) {
        const auto& source = m_interactionBubbleSides[layer];
        if (source.bgra.empty()) continue;
        ui::StretchInteractionBubbleLayer(source, 35u, 27u, fitted[layer]);
    }
    if (!m_interactionBubbleCenter.bgra.empty())
        ui::StretchInteractionBubbleLayer(m_interactionBubbleCenter, 46u, 27u, fitted[2]);
    for (int layer = 0; layer < 2; ++layer)
        ui::StretchInteractionBubbleLayer(m_interactionBubbleTriggerSides[layer], 35u, 27u, triggerFitted[layer]);
    // 普通与聚焦态使用中央及 01、03，触发效果只使用 04、06 两侧底板。
    // Normal and focus use the center plus sides 01 and 03; the trigger effect alone uses the 04 and 06 side plates.
    for (int state = 0; state < 2; ++state) for (int layer = 0; layer < 3; ++layer) {
        const auto& selected = fitted[layer];
        if (selected.bgra.empty()) continue;
        D2D1_COLOR_F color = bubbleColors[state];
        if (layer == 2) color.a = .5f;
        std::vector<std::uint8_t> pixels;
        ui::MultiplyUiTexture(selected, color, pixels);
        const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        dc->CreateBitmap(D2D1::SizeU(selected.width, selected.height), pixels.data(),
                         selected.width * 4, props, &m_interactionBubble[state][layer]);
    }
    // [GameCSS] templatecommon.css:356,361-363；[GameHTML] keyguide.thtml:593-595：触发效果中央透明度为 0，只绘制真实的两侧按下底板。
    // [GameCSS] templatecommon.css:356,361-363; [GameHTML] keyguide.thtml:593-595: triggered centers have opacity 0 and only the real pressed side plates are drawn.
    for (int layer = 0; layer < 2; ++layer) {
        const auto& selected = triggerFitted[layer];
        if (selected.bgra.empty()) continue;
        std::vector<std::uint8_t> pixels;
        ui::MultiplyUiTexture(selected, bubbleColors[2], pixels);
        const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        dc->CreateBitmap(D2D1::SizeU(selected.width, selected.height), pixels.data(),
                         selected.width * 4, props, &m_interactionBubbleTrigger[layer]);
    }

    const auto nativeProps = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    // [GameCSS] keyguide.css:336：一次预乘，绘制图标时复用，不影响计时器的白色进度纹理。
    // [GameCSS] keyguide.css:336: precompute multiply once for icons without affecting the timer's white progress texture.
    for (unsigned i=0; i<2; ++i) {
        ui::UiTexturePixels source;
        if (ui::ReadUiTextureCrop(m_wicFactory,mod,i==0 ? IDR_TEX_KEYGUIDE_00 : IDR_TEX_KEYGUIDE_01,{0,0,1024,1024},source)) {
            std::vector<std::uint8_t> pixels;
            ui::MultiplyUiTexture(source,D2D1::ColorF(246.0f/255,240.0f/255,240.0f/255,1),pixels);
            dc->CreateBitmap(D2D1::SizeU(1024,1024),pixels.data(),4096,nativeProps,&m_keyIconAtlases[i]);
        }
    }

    m_nativeGlowScratch.reserve(1024 * 160 * 4);
    dc->CreateLayer(&m_progressLayer);
    ID2D1Factory* factory = nullptr;
    dc->GetFactory(&factory);
    // [GameHTML] keyguide.thtml:54 fillmode=clockwise：缓存单位圆扇区，不在帧内分配几何或画刷。
    // [GameHTML] keyguide.thtml:54 fillmode=clockwise: cache unit-circle sectors without allocating geometry or brushes per frame.
    if (factory) for (unsigned degree = 1; degree < 360; ++degree) {
        ID2D1GeometrySink* sink = nullptr;
        if (SUCCEEDED(factory->CreatePathGeometry(&m_progressWedges[degree])) &&
            SUCCEEDED(m_progressWedges[degree]->Open(&sink))) {
            const float angle = degree * 0.01745329252f;
            sink->BeginFigure(D2D1::Point2F(.5f, .5f), D2D1_FIGURE_BEGIN_FILLED);
            sink->AddLine(D2D1::Point2F(.5f, -.5f));
            sink->AddArc(D2D1::ArcSegment(D2D1::Point2F(.5f + std::sin(angle), .5f - std::cos(angle)),
                D2D1::SizeF(1, 1), 0, D2D1_SWEEP_DIRECTION_CLOCKWISE, degree > 180 ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
        }
    }
    SafeRelease(&factory);

    // 标记初始化完成并记录当前渲染目标
    // Mark initialization as complete and record current render target
    m_loadedDc = dc;
    m_initialized = true;
    return true;
}

// [GameCSS] templatecommon.css:1538,4398 background-blend-mode:multiply：保留斜纹 RGB，不再只读 alpha。
// [GameCSS] templatecommon.css:1538,4398 background-blend-mode:multiply: preserve diagonal RGB rather than using alpha alone.
ID2D1Bitmap* OverlayAssets::CreateTintedTileBitmap(ID2D1RenderTarget* dc, AtlasId atlas, const D2D1_RECT_F& src, D2D1_COLOR_F tint) {
    if (!dc || atlas != AtlasId::Pattern00) return nullptr;
    ui::UiTexturePixels source;
    const WICRect crop{static_cast<INT>(src.left), static_cast<INT>(src.top),
                       static_cast<INT>(src.right - src.left), static_cast<INT>(src.bottom - src.top)};
    if (!ui::ReadUiTextureCrop(m_wicFactory, m_resourceModule, IDR_TEX_PATTERN_00, crop, source)) return nullptr;
    std::vector<std::uint8_t> pixels;
    ui::MultiplyUiTexture(source, tint, pixels);
    ID2D1Bitmap* tile = nullptr;
    const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(source.width, source.height), pixels.data(), source.width * 4, props, &tile))) return nullptr;
    return tile;
}

// [GameCSS] knowledgepanel2.css:174 #KnowledgeInfoDiscriptionText：底图 multiply 到底色后整块不透明，可按整块平铺。
// [GameCSS] knowledgepanel2.css:174 #KnowledgeInfoDiscriptionText: multiply the tile into the base color so the opaque block tiles as a whole.
ID2D1Bitmap* OverlayAssets::CreateBaseTileBitmap(ID2D1RenderTarget* dc, AtlasId atlas, const D2D1_RECT_F& src, D2D1_COLOR_F base) {
    if (!dc || atlas != AtlasId::Pattern00) return nullptr;
    ui::UiTexturePixels source;
    const WICRect crop{static_cast<INT>(src.left), static_cast<INT>(src.top),
                       static_cast<INT>(src.right - src.left), static_cast<INT>(src.bottom - src.top)};
    if (!ui::ReadUiTextureCrop(m_wicFactory, m_resourceModule, IDR_TEX_PATTERN_00, crop, source)) return nullptr;
    std::vector<std::uint8_t> pixels;
    ui::MultiplyUiTextureOverBase(source, base, pixels);
    ID2D1Bitmap* tile = nullptr;
    const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(source.width, source.height), pixels.data(), source.width * 4, props, &tile))) return nullptr;
    return tile;
}

// [GameCSS] itemquickslotview2.css:474-477：把图集精灵按 multiply 染色写成独立预乘位图，保留原 alpha。
// [GameCSS] itemquickslotview2.css:474-477: write an atlas sprite into a standalone premultiplied bitmap multiplied by the tint, keeping its alpha.
ID2D1Bitmap* OverlayAssets::CreateSpriteMultiplyBitmap(ID2D1RenderTarget* dc, SpriteId sprite, D2D1_COLOR_F tint) {
    if (!dc) return nullptr;
    const SpriteInfo info = GetSpriteInfo(sprite);
    const int resourceId = AtlasResourceId(info.atlas);
    if (!resourceId) return nullptr;
    ui::UiTexturePixels source;
    const WICRect crop{static_cast<INT>(info.rect.left), static_cast<INT>(info.rect.top),
                       static_cast<INT>(info.rect.right - info.rect.left),
                       static_cast<INT>(info.rect.bottom - info.rect.top)};
    if (!ui::ReadUiTextureCrop(m_wicFactory, m_resourceModule, resourceId, crop, source)) return nullptr;
    std::vector<std::uint8_t> pixels;
    ui::MultiplyUiTexture(source, tint, pixels);
    ID2D1Bitmap* bitmap = nullptr;
    const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(source.width, source.height), pixels.data(), source.width * 4, props, &bitmap)))
        return nullptr;
    return bitmap;
}

// [GameCSS] knowledgepanel2.css:163,188、templatecommon.css:587-589：按遮罩 alpha、不透明度、multiply 底色与边缘渐隐合成预乘材质位图。
// [GameCSS] knowledgepanel2.css:163,188, templatecommon.css:587-589: compose a premultiplied material bitmap from mask alpha, opacity, a multiply tint and edge fades.
ID2D1Bitmap* OverlayAssets::CreateMaskedMaterial(ID2D1RenderTarget* dc, const SpriteInfo& source, bool tile,
                                                 const SpriteInfo* mask, float opacity, const D2D1_COLOR_F* tint,
                                                 float fadeX, float fadeY, UINT width, UINT height) {
    if (!dc || !width || !height) return nullptr;
    const auto readLayer = [&](const SpriteInfo& info, ui::UiTexturePixels& pixels) {
        const WICRect crop{static_cast<INT>(info.rect.left), static_cast<INT>(info.rect.top),
                           static_cast<INT>(info.rect.right - info.rect.left),
                           static_cast<INT>(info.rect.bottom - info.rect.top)};
        return ui::ReadUiTextureCrop(m_wicFactory, m_resourceModule, AtlasResourceId(info.atlas), crop, pixels);
    };
    ui::UiTexturePixels sourcePixels;
    if (!readLayer(source, sourcePixels)) return nullptr;
    ui::UiTexturePixels maskPixels;
    if (mask && !readLayer(*mask, maskPixels)) return nullptr;
    ui::UiTexturePixels composed;
    if (!ui::ComposeMaskedLayer(sourcePixels, tile, mask ? &maskPixels : nullptr, opacity, tint,
                                fadeX, fadeY, width, height, composed)) return nullptr;
    ID2D1Bitmap* material = nullptr;
    const auto props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (FAILED(dc->CreateBitmap(D2D1::SizeU(width, height), composed.bgra.data(), width * 4, props, &material))) return nullptr;
    return material;
}

// 从图集中裁剪子图，生成可平铺小图块（不染色）
// Crop a sub-rect from the atlas into a tileable bitmap (no tint)
ID2D1Bitmap* OverlayAssets::CreateTileBitmap(ID2D1RenderTarget* dc, AtlasId atlas, const D2D1_RECT_F& src) {
    const auto idx = static_cast<std::size_t>(atlas);
    if (!dc || idx >= m_atlases.size() || !m_atlases[idx]) return nullptr;
    const float tw = src.right - src.left;
    const float th = src.bottom - src.top;
    if (tw < 1.0f || th < 1.0f) return nullptr;

    // 创建同尺寸的兼容位图渲染目标，把图集子图画进去即得到平铺小图块
    // Create a compatible render target the size of the sub-rect; drawing the atlas region into it yields the tile bitmap
    ID2D1BitmapRenderTarget* rt = nullptr;
    const D2D1_SIZE_F desired = D2D1::SizeF(tw, th);
    if (FAILED(dc->CreateCompatibleRenderTarget(&desired, nullptr, nullptr,
                                                 D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &rt)) || !rt) {
        return nullptr;
    }
    rt->BeginDraw();
    rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    // 只绘制源子图区域（src），目标铺满整个小图块
    // Draw only the source sub-rect (src), filling the whole tile as dest
    rt->DrawBitmap(m_atlases[idx], D2D1::RectF(0.0f, 0.0f, tw, th), 1.0f,
                   D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src);
    rt->EndDraw();
    ID2D1Bitmap* tile = nullptr;
    rt->GetBitmap(&tile);
    rt->Release();
    return tile;
}

// 释放全部图集位图、平铺画刷与 WIC 工厂，并复位初始化标志
// Release all atlas bitmaps, tile brushes and the WIC factory, and reset the initialized flag
void OverlayAssets::ReleaseResources() {
    for (auto& cache : m_nativeGlowCache) { SafeRelease(&cache.bitmap); cache = {}; }
    m_nativeSurfaceBuilds = m_nextGlowCache = 0;
    for (auto& pixels : m_nativeGlowPixels) pixels = {};
    for (auto*& wedge : m_progressWedges) SafeRelease(&wedge);
    SafeRelease(&m_progressLayer);
    for (auto*& atlas : m_keyIconAtlases) SafeRelease(&atlas);
    // [GameCSS] knowledgepanel2.css:163,188、templatecommon.css:587-589：知识弹窗合成材质随图集一起释放。
    // [GameCSS] knowledgepanel2.css:163,188, templatecommon.css:587-589: release the composed knowledge popup materials with the atlases.
    SafeRelease(&m_knowledgeInkPlate);
    SafeRelease(&m_knowledgeNoiseCircle);
    SafeRelease(&m_knowledgeDecoLineHorizontal);
    SafeRelease(&m_knowledgeDecoLineVertical);
    SafeRelease(&m_knowledgeDecoLineVerticalShort);
    SafeRelease(&m_radialCursorLine);
    SafeRelease(&m_radialCursorPoint);
    SafeRelease(&m_radialCursorTip);
    SafeRelease(&m_radialCursorArrow);
    for (auto& state : m_interactionBubble) for (auto& layer : state) SafeRelease(&layer);
    for (auto& layer : m_interactionBubbleTrigger) SafeRelease(&layer);
    // 先释放图集位图
    // Release the atlas bitmaps first
    for (ID2D1Bitmap*& bmp : m_atlases) {
        SafeRelease(&bmp);
    }
    SafeRelease(&m_noiseGrainBrush);
    SafeRelease(&m_noiseGrainTile);
    SafeRelease(&m_scrollThumbBrush);
    SafeRelease(&m_scrollThumbTile);
    m_fourWayBorder.Reset();
    SafeRelease(&m_tabGlowBrush);
    SafeRelease(&m_tabGlowTile);
    for (ID2D1BitmapBrush*& b : m_tileBrushes) {
        SafeRelease(&b);
    }
    for (ID2D1Bitmap*& bmp : m_tiles) {
        SafeRelease(&bmp);
    }
    SafeRelease(&m_wicFactory);
    m_resourceModule = nullptr;
    m_loadedDc = nullptr;
    m_initialized = false;
}

// 把图集的指定子区域绘制到目标矩形
// Draw a sub-rect of an atlas into the dest rect
void OverlayAssets::DrawAtlasRegion(ID2D1RenderTarget* dc, AtlasId atlas, const D2D1_RECT_F& src, const D2D1_RECT_F& dest, float opacity) {
    if (!dc) return;
    const auto idx = static_cast<std::size_t>(atlas);
    if (idx >= m_atlases.size() || !m_atlases[idx]) return;
    dc->DrawBitmap(m_atlases[idx], dest, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src);
}

void OverlayAssets::DrawKeyIconRegion(ID2D1RenderTarget* dc, AtlasId atlas, const D2D1_RECT_F& src, const D2D1_RECT_F& dest, float opacity) {
    const int index = atlas == AtlasId::Keyguide00 ? 0 : atlas == AtlasId::Keyguide01 ? 1 : -1;
    if (dc && index >= 0 && m_keyIconAtlases[index]) dc->DrawBitmap(m_keyIconAtlases[index],dest,opacity,D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,&src);
    else DrawAtlasRegion(dc,atlas,src,dest,opacity);
}

void OverlayAssets::DrawKeyProgress(ID2D1RenderTarget* dc, const D2D1_RECT_F& icon, bool pad, float progress) {
    if (!dc) return;
    // [GameCSS] keyguide.css:360-375：居中放大到图标的 120%，背景和进度使用各输入设备的原图。
    // [GameCSS] keyguide.css:360-375: center at 120% of the icon and use each input device's original background and fill.
    const float dx = (icon.right-icon.left) * .1f, dy = (icon.bottom-icon.top) * .1f;
    const D2D1_RECT_F r{icon.left-dx, icon.top-dy, icon.right+dx, icon.bottom+dy};
    DrawSprite(dc, pad ? SpriteId::PadProgressBg : SpriteId::KeyProgressBg, r);
    if (progress <= 0) return;
    const auto bar = pad ? SpriteId::PadProgressBar : SpriteId::KeyProgressBar;
    if (progress >= 1) { DrawSprite(dc, bar, r); return; }
    const auto degree = std::clamp(static_cast<unsigned>(progress * 360), 1u, 359u);
    if (!m_progressWedges[degree] || !m_progressLayer) return;
    const auto transform = D2D1::Matrix3x2F::Scale(r.right-r.left, r.bottom-r.top) * D2D1::Matrix3x2F::Translation(r.left, r.top);
    dc->PushLayer(D2D1::LayerParameters(r, m_progressWedges[degree], D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, transform), m_progressLayer);
    DrawSprite(dc, bar, r);
    dc->PopLayer();
}

void OverlayAssets::DrawNativeGlow(ID2D1RenderTarget* dc, NativeGlow kind, const D2D1_RECT_F& bounds, float opacity, float maskOffsetX) {
    if (!dc || opacity <= 0 || bounds.right <= bounds.left || bounds.bottom <= bounds.top) return;
    const UINT width = std::clamp(UINT(std::ceil(bounds.right-bounds.left)), 1u, dc->GetMaximumBitmapSize()-2);
    const UINT height = std::clamp(UINT(std::ceil(bounds.bottom-bounds.top)), 1u, dc->GetMaximumBitmapSize()-2);
    const UINT uploadWidth = width+2, uploadHeight = height+2;
    GlowCache* cache = nullptr;
    for (auto& c : m_nativeGlowCache) if (c.width == width && c.height == height && c.kind == kind && c.maskOffsetX == maskOffsetX) { cache = &c; break; }
    if (!cache) {
        // 动画仅改变自身缓存；LRU 保留本帧仍在使用的静态材质，避免 8 槽轮换造成全帧反复合成。
        // Animation replaces only cold entries; LRU retains static materials used this frame instead of thrashing an eight-slot ring.
        cache = &*std::min_element(m_nativeGlowCache.begin(),m_nativeGlowCache.end(),
            [](const auto& a,const auto& b) { return a.used<b.used; });
        if (!cache->bitmap || uploadWidth>cache->capacityWidth || uploadHeight>cache->capacityHeight) {
            const UINT capacityWidth=std::min(dc->GetMaximumBitmapSize(),std::max(cache->capacityWidth,(uploadWidth+63u)&~63u));
            const UINT capacityHeight=std::min(dc->GetMaximumBitmapSize(),std::max(cache->capacityHeight,(uploadHeight+31u)&~31u));
            SafeRelease(&cache->bitmap);
            const auto props=D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,D2D1_ALPHA_MODE_PREMULTIPLIED));
            if (FAILED(dc->CreateBitmap(D2D1::SizeU(capacityWidth,capacityHeight),nullptr,0,props,&cache->bitmap))) { cache->width=0; return; }
            cache->capacityWidth=capacityWidth;cache->capacityHeight=capacityHeight;
        }
        ++m_nativeSurfaceBuilds;
        // [GameCSS] keyguide.css:319、tabbar.css:68,77,80：线性采样预乘 RGBA，遮罩只乘覆盖率，颜色仅做指定的 multiply。
        // [GameCSS] keyguide.css:319, tabbar.css:68,77,80: sample premultiplied RGBA linearly, multiply coverage by masks and color only by the specified tint.
        auto sample = [](const ui::UiTexturePixels& p, float u, float v, bool wrap) {
            std::array<float, 4> out{};
            if (p.bgra.empty() || (!wrap && (u < 0 || v < 0 || u >= 1 || v >= 1))) return out;
            const float x = u*p.width-.5f, y = v*p.height-.5f;
            const int ix = int(std::floor(x)), iy = int(std::floor(y));
            for (int j=0; j<2; ++j) for (int i=0; i<2; ++i) {
                const auto coord = [wrap](int a, int n) { return wrap ? (a%n+n)%n : std::clamp(a,0,n-1); };
                const auto offset = (std::size_t(coord(iy+j,p.height))*p.width+coord(ix+i,p.width))*4;
                const float weight = (i ? x-ix : 1-(x-ix))*(j ? y-iy : 1-(y-iy));
                const float alpha = p.bgra[offset+3]/255.0f;
                for (int c=0; c<3; ++c) out[c] += p.bgra[offset+c]/255.0f*alpha*weight;
                out[3] += alpha*weight;
            }
            return out;
        };
        m_nativeGlowScratch.resize(std::size_t(uploadWidth)*uploadHeight*4);
        // [GameCSS] templatecommon.css:2856,2962-2967：弹窗背景 100px、顶点线 250px，其余装饰线 200px 渐隐；itemquickslotview2.css:59 轮盘中心线为 100px。
        // [GameCSS] templatecommon.css:2856,2962-2967: modal edges fade over 100px, top dots over 250px and other rules over 200px; itemquickslotview2.css:59 gives the wheel center rule 100px.
        const float fadeWidth = kind==NativeGlow::RadialRune ? 10.0f : kind==NativeGlow::ItemTooltipLine ? 100.0f :
            kind==NativeGlow::ModalBackground ? 100.0f : kind==NativeGlow::ModalDotsTop ? 250.0f :
            kind>=NativeGlow::ModalLine ? 200.0f : kind==NativeGlow::TabLine ? 20.0f : kind==NativeGlow::TabFocusLine ? 30.0f : 60.0f;
        auto gradient = ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Vertical,
            float(width), float(height), 1.0f, fadeWidth);
        // [GameHTML] settingsview.html:66,68；[GameCSS] templatecommon.css:1535：按节点自身宽度量化渐变，不复用全局坐标画刷。
        // [GameHTML] settingsview.html:66,68; [GameCSS] templatecommon.css:1535: quantize gradients against each node's width instead of a global-coordinate brush.
        if (kind==NativeGlow::RowBase)
            gradient=ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Left,float(width),float(height),1,{}, {},1,.6f);
        else if (kind==NativeGlow::RowDiagonal)
            gradient=ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Right,float(width),float(height),1.0f,600.0f,100.0f,1.0f,.3f);
        else if (kind==NativeGlow::RowFocus)
            gradient=ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Right,float(width),float(height),1.0f,635.625366f,1.0f,.5f,.1f);
        // [GameCSS] alertsystemview.css:41,46,109-113：事件底板与装饰线沿各自节点坐标计算遮罩。
        // [GameCSS] alertsystemview.css:41,46,109-113: event background and rules compute masks in their own node coordinates.
        if (kind==NativeGlow::EventGradation)
            gradient=ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Left,float(width),float(height),1.0f,100.0f);
        else if (kind==NativeGlow::EventTextLine)
            gradient=ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Right,200.0f,float(height),1.0f,60.0f);
        else if (kind>=NativeGlow::EventLine1) {
            const bool vertical=kind==NativeGlow::EventLine4 || kind==NativeGlow::EventLine5;
            gradient=ui::shader::QuantizeMaskGradient(kind==NativeGlow::EventLine4 ? ui::shader::MaskGradientDirection::None :
                vertical ? ui::shader::MaskGradientDirection::Horizontal : ui::shader::MaskGradientDirection::Vertical,
                float(width),float(height),1,kind==NativeGlow::EventLine2 ? 30.0f : 20.0f);
        }
        // [GameHTML] settingsview.html:35 的原生行宽为 1000；窄虚拟键是项目扩展，复用该模板归一化渐变。
        // [GameHTML] settingsview.html:35 sets native rows to 1000; compact virtual keys are a project extension reusing that template's normalized gradient.
        // 原生有符号宽度打包的溢出行为未确认；不得把不支持的宽度变成全透明按钮。
        // Native signed-width packing overflow is unverified; unsupported widths must not turn buttons fully transparent.
        if (!gradient && kind==NativeGlow::RowDiagonal)
            gradient=ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Right,1000,float(height),1.0f,600.0f,100.0f,1.0f,.3f);
        else if (!gradient && kind==NativeGlow::RowFocus)
            gradient=ui::shader::QuantizeMaskGradient(ui::shader::MaskGradientDirection::Right,1000,float(height),1.0f,635.625366f,1.0f,.5f,.1f);
        for (UINT y=0; y<height; ++y) for (UINT x=0; x<width; ++x) {
            const float px=x+.5f, py=y+.5f;
            std::array<float,4> color{};
            float mask=1;
            if (kind == NativeGlow::Keyguide || kind == NativeGlow::TabHover) {
                const bool key = kind == NativeGlow::Keyguide;
                color = sample(m_nativeGlowPixels[key ? 0 : 2],px/width,py/height,false);
                const float size = key ? 40.0f : 35.0f;
                mask = key && py>=40 ? 0 : sample(m_nativeGlowPixels[key ? 1 : 3],(px+maskOffsetX)/size,py/size,true)[3];
            } else if (kind == NativeGlow::TabFocus) {
                color = sample(m_nativeGlowPixels[4],px/35,py/35,true);
                color[0] *= 196.0f/255; color[1] *= 231.0f/255;
                mask = sample(m_nativeGlowPixels[2],(px-10)/180,py/40,false)[3];
            } else if (kind == NativeGlow::TabLight) {
                color = sample(m_nativeGlowPixels[5],px/240,(py-80)/160,false);
                color[0] *= 175.0f/255; color[1] *= 229.0f/255;
            } else if (kind>=NativeGlow::EventGradation) {
                // [GameCSS] alertsystemview.css:41：黑色半圆渐隐底。
                // [GameCSS] alertsystemview.css:41: black half-circle backdrop.
                if (kind==NativeGlow::EventGradation) {
                    color=sample(m_nativeGlowPixels[15],px/width,py/height,false);
                    color[0]=color[1]=color[2]=0;
                    mask=gradient ? ui::shader::SampleMaskGradient(*gradient,px/width,py/height) : 0;
                } else {
                    // [GameCSS] cdcommon.css:48-51,109；alertsystemview.css:46,109-113：文字线白色，背景装饰线 #222325，原生尺寸平铺。
                    // [GameCSS] cdcommon.css:48-51,109; alertsystemview.css:46,109-113: white text rule, #222325 background rules and native-size tiling.
                    const unsigned index=kind==NativeGlow::EventLine1 ? 16 : kind==NativeGlow::EventLine4 ? 18 : kind==NativeGlow::EventLine5 ? 19 : 17;
                    const auto& pixels=m_nativeGlowPixels[index];
                    color=sample(pixels,px/pixels.width,py/pixels.height,true);
                    const bool textLine=kind==NativeGlow::EventTextLine;
                    color[0]*=(textLine ? 240.0f : 37.0f)/255;
                    color[1]*=(textLine ? 240.0f : 35.0f)/255;
                    color[2]*=(textLine ? 246.0f : 34.0f)/255;
                    mask=gradient ? ui::shader::SampleMaskGradient(*gradient,px/width,py/height) : 0;
                }
            } else if (kind>=NativeGlow::ToastShort0) {
                // [GameHTML] alertsystemoverview.html:15-16：20×30 与 28×38 平铺，multiply #181818，title_bg_07 遮罩。
                // [GameHTML] alertsystemoverview.html:15-16: 20x30 and 28x38 tiling, multiply #181818, title_bg_07 mask.
                // [GameCSS] alertsystemview.css:889：面板标签 multiply #1c1c1c；水墨着色器未重现，只使用原始标签。
                // [GameCSS] alertsystemview.css:889: panel label multiply #1c1c1c; the ink shader is not reproduced, only the original label is used.
                const bool panel=kind==NativeGlow::ToastPanel, second=kind==NativeGlow::ToastShort1;
                color=panel ? sample(m_nativeGlowPixels[14],px/width,py/height,false) :
                    sample(m_nativeGlowPixels[second ? 12 : 11],px/(second ? 28 : 20),py/(second ? 38 : 30),true);
                for (int c=0;c<3;++c) color[c]*=(panel ? 28.0f : 24.0f)/255;
                mask=panel ? 1.0f : sample(m_nativeGlowPixels[13],px/width,py/height,false)[3];
            } else if (kind==NativeGlow::SettingsBackdrop) {
                // [GameCSS] settingsview.css:57 #MainMenuDimmed.setting-mask-image：无遮罩，原尺寸 256px 噪点正片叠底 #171717。
                // [GameCSS] settingsview.css:57 #MainMenuDimmed.setting-mask-image: no mask, native 256px noise multiplied by #171717.
                color=sample(m_nativeGlowPixels[7],px/256.0f,py/256.0f,true);
                for (int c=0;c<3;++c) color[c]*=23.0f/255;
            } else if (kind==NativeGlow::RadialBackdrop || kind==NativeGlow::RadialHeader) {
                // [GameHTML] itemquickslotview2.html:57；[GameCSS] cdcommon.css:9,109、templatecommon.css:1907：原噪点平铺，乘指定底色，再应用独立 alpha 遮罩。
                // [GameHTML] itemquickslotview2.html:57; [GameCSS] cdcommon.css:9,109, templatecommon.css:1907: tile native noise, multiply by the specified base color, then apply the separate alpha mask.
                const bool backdrop=kind==NativeGlow::RadialBackdrop;
                const float tileSize=backdrop ? 256.0f : 88.0f;
                color=sample(m_nativeGlowPixels[7],px/tileSize,py/tileSize,true);
                color[0]*=(backdrop ? 37.0f : 58.0f)/255;
                color[1]*=(backdrop ? 35.0f : 58.0f)/255;
                color[2]*=(backdrop ? 34.0f : 58.0f)/255;
                mask=sample(m_nativeGlowPixels[backdrop ? 20 : 21],px/width,py/height,false)[3];
            } else if (kind==NativeGlow::RadialRune) {
                // [GameCSS] cdcommon.css:56、templatecommon.css:1918：noise_02 按 35px 平铺，符文遮罩保持原宽高比，两端渐隐 10px。
                // [GameCSS] cdcommon.css:56, templatecommon.css:1918: tile noise_02 at 35px, preserve the rune mask aspect ratio and fade its ends over 10px.
                color=sample(m_nativeGlowPixels[23],px/35.0f,py/35.0f,true);
                color[0]*=240.0f/255; color[1]*=240.0f/255; color[2]*=246.0f/255;
                mask=sample(m_nativeGlowPixels[22],px/(35.0f*500.0f/87.0f),py/35.0f,true)[3];
                mask*=gradient ? ui::shader::SampleMaskGradient(*gradient,px/width,py/height) : 0;
            } else if (kind>=NativeGlow::RowBase) {
                // [GameHTML] settingsview.html:66,69；[GameCSS] templatecommon.css:1535：背景使用墨纹 RGBA，斜纹使用墨纹 alpha 作遮罩。
                // [GameHTML] settingsview.html:66,69; [GameCSS] templatecommon.css:1535: backgrounds use ink RGBA, while the diagonal uses ink alpha as its mask.
                const auto ink=sample(m_nativeGlowPixels[9],px/width,py/height,false);
                const bool diagonal=kind==NativeGlow::RowDiagonal, focus=kind==NativeGlow::RowFocus;
                color=diagonal ? sample(m_nativeGlowPixels[10],px/60,py/60,true) : ink;
                color[0]*=(diagonal ? 54.0f : focus ? 166.0f : 35.0f)/255;
                color[1]*=(diagonal ? 59.0f : focus ? 214.0f : 36.0f)/255;
                color[2]*=(diagonal ? 63.0f : focus ? 238.0f : 37.0f)/255;
                mask=(diagonal ? ink[3] : 1.0f)*(gradient ? ui::shader::SampleMaskGradient(*gradient,px/width,py/height) : 0);
            } else if (kind == NativeGlow::ItemTooltipLine) {
                // [GameCSS] cdcommon.css:46 .common-decoline-noise：noise_02_alpha 按 128px 平铺、background-color #f6f0f0 正片叠底。
                // [GameCSS] cdcommon.css:46 .common-decoline-noise: noise_02_alpha tiled at 128px with the #f6f0f0 multiply.
                color = sample(m_nativeGlowPixels[6], px/128.0f, py/128.0f, true);
                color[0] *= 246.0f/255; color[1] *= 240.0f/255; color[2] *= 240.0f/255;
                mask = gradient ? ui::shader::SampleMaskGradient(*gradient,px/width,py/height) : 0;
            } else if (kind>=NativeGlow::ModalBackground) {
                // [GameCSS] cdcommon.css:46,54,116：噪声 256px、装饰噪声 128px、圆点 18×3px；保留 multiply。
                // [GameCSS] cdcommon.css:46,54,116: 256px noise, 128px rule noise and 18x3px dots, preserving multiply.
                const bool background=kind==NativeGlow::ModalBackground;
                const bool dots=kind==NativeGlow::ModalDotsTop || kind==NativeGlow::ModalDotsBottom;
                color=sample(m_nativeGlowPixels[background ? 7 : dots ? 8 : 6],px/(background ? 256 : dots ? 18 : 128),py/(dots ? 3 : background ? 256 : 128),true);
                color[0]*=(background ? 44.0f : 240.0f)/255;
                color[1]*=(background ? 42.0f : 240.0f)/255;
                color[2]*=(background ? 41.0f : 246.0f)/255;
                mask=gradient ? ui::shader::SampleMaskGradient(*gradient,px/width,py/height) : 0;
            } else {
                // [GameCSS] tabbar.css:66,73：装饰线沿两端分别以 60px、20px 渐隐。
                // [GameCSS] tabbar.css:66,73: fade decoration-line ends over 60px and 20px respectively.
                color = kind == NativeGlow::TabFocusLine ? std::array<float,4>{1,1,1,1} : sample(m_nativeGlowPixels[6],px/128,py/128,true);
                const bool gold = kind == NativeGlow::TabLine;
                if (gold) { color[0] *= 113.0f/255; color[1] *= 216.0f/255; }
                mask = gradient ? ui::shader::SampleMaskGradient(*gradient,px/width,py/height) : 0;
            }
            for (int c=0; c<4; ++c) m_nativeGlowScratch[(std::size_t(y+1)*uploadWidth+x+1)*4+c] =
                std::uint8_t(std::lround(std::clamp(color[c]*mask,0.0f,1.0f)*255));
        }
        // [GameCSS] keyguide.css:319、tabbar.css:66-80：围绕合成材质复制一圈边缘像素，保持线性采样的 clamp 语义。
        // [GameCSS] keyguide.css:319, tabbar.css:66-80: extrude the composed surface edges by one pixel to preserve linear clamp sampling.
        // DrawBitmap 的源矩形不会隔离大缓存中的旧像素；小数缩放时边缘不能采入旧辉光或装饰线。
        // DrawBitmap's source rectangle does not isolate stale pixels in oversized caches; fractional scaling must not sample old glows or rules.
        auto* pixels=m_nativeGlowScratch.data();
        const auto stride=uploadWidth*4;
        for (UINT y=1;y<=height;++y) {
            auto* row=pixels+std::size_t(y)*stride;
            std::memcpy(row,row+4,4);
            std::memcpy(row+(width+1)*4,row+width*4,4);
        }
        std::memcpy(pixels,pixels+stride,stride);
        std::memcpy(pixels+std::size_t(height+1)*stride,pixels+std::size_t(height)*stride,stride);
        const D2D1_RECT_U upload{0,0,uploadWidth,uploadHeight};
        if (FAILED(cache->bitmap->CopyFromMemory(&upload,pixels,stride))) return;
        cache->kind=kind; cache->width=width; cache->height=height; cache->maskOffsetX=maskOffsetX;
    }
    cache->used=++m_nextGlowCache;
    const D2D1_RECT_F source{1,1,float(width+1),float(height+1)};
    dc->DrawBitmap(cache->bitmap,bounds,std::clamp(opacity,0.0f,1.0f),D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,&source);
}

void OverlayAssets::DrawRadialBackdrop(ID2D1RenderTarget* dc, const D2D1_RECT_F& bounds, float opacity) {
    // [GameCSS] cdcommon.css:9 #MainMenuDimmed opacity 0.9；itemquickslotview2.css:6 仅覆盖渐变起始透明度，不改变纹理遮罩。
    // [GameCSS] cdcommon.css:9 #MainMenuDimmed opacity 0.9; itemquickslotview2.css:6 only overrides gradient start opacity, retaining the texture mask.
    DrawNativeGlow(dc,NativeGlow::RadialBackdrop,bounds,ui::shader::NativeTextureOpacity(0.9f)*opacity);
}

void OverlayAssets::DrawRadialHeaderChrome(ID2D1RenderTarget* dc, D2D1_POINT_2F center, float opacity, float runeOpacity) {
    // [GameCSS] templatecommon.css:1882,1911：顶部横幅与符文位于轮盘暗盘（半径 325px）上方安全区，中心在环心上方 380px。
    // [GameCSS] templatecommon.css:1882,1911: the top banner and rune sit in the safe zone above the 325px wheel wash, centered 380px above wheel center.
    const float headerY=center.y-380.0f;
    // [GameCSS] templatecommon.css:1907 #QuickSlotItemBg：独立节点宽 1280px，高 100px，opacity 0.75，按 left:50% 与 top:-48px 相对其父节点定位。
    // [GameCSS] templatecommon.css:1907 #QuickSlotItemBg: an independent 1280x100px node with opacity 0.75, positioned by left:50% and top:-48px within its parent.
    // 父节点的完整尺寸与原点未在提取样式中直接给出，当前横幅位置沿用已审计的游戏视觉参照。
    // The extracted styles do not directly establish the parent size & origin; retain the audited game-visual placement for the banner.
    DrawNativeGlow(dc,NativeGlow::RadialHeader,{center.x-640,headerY-48,center.x+640,headerY+52},
        ui::shader::NativeTextureOpacity(0.75f)*opacity);
    // [GameCSS] templatecommon.css:1912 #QuickSlotItemListSection：独立 900×100px 节点，top:-80px，left:50%。
    // [GameCSS] templatecommon.css:1912 #QuickSlotItemListSection: an independent 900x100px node at top:-80px and left:50%.
    const float sectionY=center.y-380.0f;
    // [GameCSS] templatecommon.css:1918 #QuickSlotItemDecoBigRune：该 section 内的 720×35px 节点，top:-16px，left:50%，opacity 0.002。
    // [GameCSS] templatecommon.css:1918 #QuickSlotItemDecoBigRune: a 720x35px node within the section, at top:-16px and left:50%, opacity 0.002.
    DrawNativeGlow(dc,NativeGlow::RadialRune,{center.x-360,sectionY-16,center.x+360,sectionY+19},
        ui::shader::NativeTextureOpacity(0.002f)*runeOpacity*opacity);
}

void OverlayAssets::DrawRadialHeaderFocus(ID2D1RenderTarget* dc, float centerX, float textBottom, ULONGLONG elapsed) {
    if (!dc) return;
    // [GameCSS] itemquickslotview2.css:154 .quickslot-tabbar-header-focus-light：光晕宽 170px，高 170px，bottom:-83px，left:5px；
    // [GameCSS] itemquickslotview2.css:154 .quickslot-tabbar-header-focus-light: 170x170px glow at bottom:-83px and left:5px;
    // [GameCSS] itemquickslotview2.css:155-156 父节点宽 180px，高 54px，左边缘在标题中心向左 90px。
    // [GameCSS] itemquickslotview2.css:155-156 the 180x54px parent starts 90px left of the header center.
    const float textLeft = centerX - 90.0f;
    static constexpr float kLightKeys[][2] = {
        {0.00f, .20f}, {0.10f, .15f}, {0.22f, .25f}, {0.34f, .22f}, {0.42f, .30f}, {0.50f, .24f},
        {0.62f, .27f}, {0.74f, .18f}, {0.85f, .22f}, {0.92f, .15f}, {1.00f, .20f}};
    const float lightPhase = static_cast<float>(elapsed % 1500ull) / 1500.0f;
    float lightWeight = kLightKeys[0][1];
    for (std::size_t i = 1; i < std::size(kLightKeys); ++i) {
        if (lightPhase > kLightKeys[i][0]) continue;
        const float span = kLightKeys[i][0] - kLightKeys[i - 1][0];
        const float t = span > 0.0f ? (lightPhase - kLightKeys[i - 1][0]) / span : 1.0f;
        lightWeight = kLightKeys[i - 1][1] + (kLightKeys[i][1] - kLightKeys[i - 1][1]) * t;
        break;
    }
    DrawSprite(dc, SpriteId::Quickslot_TabLight,
        {textLeft + 5.0f, textBottom + 83.0f - 170.0f,
         textLeft + 5.0f + 170.0f, textBottom + 83.0f},
        ui::shader::NativeTextureOpacity(lightWeight));
    // [GameCSS] gamecommon.css:2593-2602 @keyframes header-focus-ring：0.4s，重量关键帧的缩放 & 透明度线性插值。
    // [GameCSS] gamecommon.css:2593-2602 @keyframes header-focus-ring: 0.4s, linear interpolation of weighted scale & opacity keyframes.
    static constexpr float kRingKeys[][4] = {
        {0.00f, 1.00f, 1.00f, .40f}, {0.12f, 1.00f, 1.00f, .70f},
        {0.20f, 1.05f, 1.01f, .30f}, {0.37f, 1.05f, 1.01f, .60f},
        {0.50f, .98f, .99f, .40f}, {0.62f, .98f, .99f, .70f},
        {0.73f, 1.06f, 1.02f, .50f}, {0.83f, 1.06f, 1.02f, .80f},
        {1.00f, 1.00f, 1.00f, .40f}};
    const float ringPhase = static_cast<float>(elapsed % 400ull) / 400.0f;
    float ringScaleX = 1, ringScaleY = 1, ringWeight = .4f;
    for (std::size_t i = 1; i < std::size(kRingKeys); ++i) {
        if (ringPhase > kRingKeys[i][0]) continue;
        const float span = kRingKeys[i][0] - kRingKeys[i - 1][0];
        const float t = span > 0.0f ? (ringPhase - kRingKeys[i - 1][0]) / span : 1.0f;
        ringScaleX = kRingKeys[i - 1][1] + (kRingKeys[i][1] - kRingKeys[i - 1][1]) * t;
        ringScaleY = kRingKeys[i - 1][2] + (kRingKeys[i][2] - kRingKeys[i - 1][2]) * t;
        ringWeight = kRingKeys[i - 1][3] + (kRingKeys[i][3] - kRingKeys[i - 1][3]) * t;
        break;
    }
    // [GameCSS] itemquickslotview2.css:153-156 圆环 left:63px、自身宽 55px；在同一 180×54px 相对定位区内水平居中。
    // [GameCSS] itemquickslotview2.css:153-156 ring left:63px, width 55px; its center aligns with the 180x54px relative header box.
    const float rimCenterX = centerX;
    const float rimCenterY = textBottom + 22.0f - 27.5f;
    // 按当前变换叠加焦点圆环缩放，绘制结束后恢复原变换。
    // Compose ring scaling onto the current transform, then restore the original transform.
    D2D1_MATRIX_3X2_F previous{};
    dc->GetTransform(&previous);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(ringScaleX, ringScaleY, {rimCenterX, rimCenterY}) * previous);
    DrawSprite(dc, SpriteId::Quickslot_TabRim,
        {rimCenterX - 27.5f, rimCenterY - 27.5f, rimCenterX + 27.5f, rimCenterY + 27.5f},
        ui::shader::NativeTextureOpacity(ringWeight));
    dc->SetTransform(previous);
    // [GameCSS] itemquickslotview2.css:152 .quickslot-tabbar-header-focus：90x30，bottom:-10px，水平居中。
    // [GameCSS] itemquickslotview2.css:152 .quickslot-tabbar-header-focus: 90x30, bottom:-10px, centered.
    DrawSprite(dc, SpriteId::Quickslot_TabCheck,
        {centerX - 45.0f, textBottom + 10.0f - 30.0f, centerX + 45.0f, textBottom + 10.0f});
}

// 用预生成的平铺画刷填充目标矩形
// Fill the dest rect with the pre-generated tile brush
void OverlayAssets::DrawTiled(ID2D1RenderTarget* dc, SpriteId tile, const D2D1_RECT_F& dest, float opacity) {
    if (!dc) return;
    int slot = -1;
    // SpriteId 到平铺槽位的映射
    // Map the SpriteId to its tile slot
    switch (tile) {
        case SpriteId::Pattern_Noise01:         slot = 0; break;
        case SpriteId::Pattern_Diagonal01Alpha: slot = 1; break;
        case SpriteId::Pattern_Diagonal02:      slot = 2; break;
        case SpriteId::Tile_Noise_Dark:         slot = 3; break;
        case SpriteId::Tile_Noise_GaugeBack:    slot = 4; break;
        case SpriteId::Tile_Band_Diag:          slot = 5; break;
        // [GameCSS] knowledgepanel2.css:174 描述牌斜纹与 cdcommon.css:46 装饰线噪点各占一个槽位。
        // [GameCSS] knowledgepanel2.css:174 description diagonal and cdcommon.css:46 deco-line noise each own a slot.
        case SpriteId::Pattern_Diagonal06:      slot = 6; break;
        case SpriteId::Pattern_Noise02Alpha:    slot = 7; break;
        default: return;
    }
    if (slot < 0 || static_cast<std::size_t>(slot) >= kTileSlotCount) return;
    ID2D1BitmapBrush* brush = m_tileBrushes[slot];
    if (!brush) return;
    // 临时把透明度叠加到画刷上，绘制后恢复，避免污染画刷状态
    // Temporarily multiply the opacity into the brush, then restore it so the brush state is untouched
    const float old = brush->GetOpacity();
    brush->SetOpacity(old * opacity);
    dc->FillRectangle(dest, brush);
    brush->SetOpacity(old);
}

// 获取预创建平铺画刷（如 Pattern_Diagonal01Alpha 等）
// Get pre-created tile brush (e.g. Pattern_Diagonal01Alpha)
ID2D1BitmapBrush* OverlayAssets::GetTileBrush(SpriteId tile) const {
    int slot = -1;
    switch (tile) {
        case SpriteId::Pattern_Noise01:         slot = 0; break;
        case SpriteId::Pattern_Diagonal01Alpha: slot = 1; break;
        case SpriteId::Pattern_Diagonal02:      slot = 2; break;
        case SpriteId::Tile_Noise_Dark:         slot = 3; break;
        case SpriteId::Tile_Noise_GaugeBack:    slot = 4; break;
        case SpriteId::Tile_Band_Diag:          slot = 5; break;
        case SpriteId::Pattern_Diagonal06:      slot = 6; break;
        case SpriteId::Pattern_Noise02Alpha:    slot = 7; break;
        default: return nullptr;
    }
    return (slot >= 0 && static_cast<std::size_t>(slot) < kTileSlotCount) ? m_tileBrushes[slot] : nullptr;
}

// 把图集中的单个精灵绘制到目标矩形
// Draw a single sprite from an atlas into the dest rect
void OverlayAssets::DrawSprite(ID2D1RenderTarget* dc, SpriteId id, const D2D1_RECT_F& dest, float opacity) {
    if (!dc || id == SpriteId::None) return;
    const SpriteInfo info = GetSpriteInfo(id);
    const auto atlasIdx = static_cast<std::size_t>(info.atlas);
    if (atlasIdx >= m_atlases.size() || !m_atlases[atlasIdx]) return;

    dc->DrawBitmap(
        m_atlases[atlasIdx],
        dest,
        opacity,
        D2D1_BITMAP_INTERPOLATION_MODE_LINEAR,
        &info.rect
    );
}

// [GameHTML] keyguide.thtml:571-573,593-595：普通与按下态分别读取独立两侧原图；中央层仅随普通或聚焦态变色。
// [GameHTML] keyguide.thtml:571-573,593-595: normal and pressed stages use separate side sources; only the center follows normal or focus color.
// [GameCSS] templatecommon.css:355-363：中央 02 与两侧 01、03 按状态着色，按下态中央隐藏，左右改用 04、06。
// [GameCSS] templatecommon.css:355-363: center 02 and sides 01 & 03 follow state colors; pressed hides center and uses sides 04 & 06.
void OverlayAssets::DrawInteractionBubble(ID2D1RenderTarget* dc, const D2D1_RECT_F& centerPlate,
                                          const D2D1_RECT_F& leftPlate, const D2D1_RECT_F& rightPlate,
                                          bool trigger, bool focus) {
    if (!dc) return;
    const int state = focus ? 1 : 0;
    // [GameCSS] templatecommon.css:361：按下态中央层 opacity: 0；templatecommon.css:356：独立两侧使用 #f4f4f4。
    // [GameCSS] templatecommon.css:361 sets pressed center opacity to 0; templatecommon.css:356 colors separate sides #f4f4f4.
    for (int layer = 0; layer < 2; ++layer) {
        ID2D1Bitmap* bitmap = trigger ? m_interactionBubbleTrigger[layer] : m_interactionBubble[state][layer];
        if (bitmap) {
            dc->DrawBitmap(bitmap, layer == 0 ? leftPlate : rightPlate, 1.0f,
                           D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }
    if (!trigger && m_interactionBubble[state][2]) {
        // [GameCSS] templatecommon.css:360：中央板随标签增长；原图共 147×77px，按目标矩形拉伸。
        // [GameCSS] templatecommon.css:360: the center follows label width; its 147x77px source stretches to the target rectangle.
        // 纹理已在创建位图时预乘，绘制不做逐帧运算。
        // The bitmap is premultiplied once during creation, with no per-frame pixel work.
        dc->DrawBitmap(m_interactionBubble[state][2], centerPlate, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
}

// 用 tint 画刷以精灵 alpha 遮罩染色绘制
// Draw a sprite tinted with the given brush through its alpha mask
void OverlayAssets::DrawSpriteTinted(ID2D1RenderTarget* dc, SpriteId id, const D2D1_RECT_F& dest, ID2D1Brush* tint) {
    if (!dc || !tint || id == SpriteId::None) return;
    const SpriteInfo info = GetSpriteInfo(id);
    const auto idx = static_cast<std::size_t>(info.atlas);
    if (idx >= m_atlases.size() || !m_atlases[idx]) return;
    const D2D1_ANTIALIAS_MODE prev = dc->GetAntialiasMode();
    // FillOpacityMask 要求非抗锯齿模式，绘制后恢复原模式
    // FillOpacityMask requires non-antialiased mode; the previous mode is restored afterwards
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);
    dc->FillOpacityMask(m_atlases[idx], tint, D2D1_OPACITY_MASK_CONTENT_GRAPHICS, &dest, &info.rect);
    dc->SetAntialiasMode(prev);
}

// [GameCSS] itemquickslotview2.css:474 .radial-cursor-line background-repeat repeat-x、background-size 270px 9px：
// 按 naturalWidth 换算源裁切宽度，只画平铺贴图的首段，保持 2x 纹理的等比细线。
// [GameCSS] itemquickslotview2.css:474 .radial-cursor-line repeats along x at 270px x 9px:
// convert naturalWidth to a source crop width and draw only the head of the tile, keeping the 2x texture's aspect.
void OverlayAssets::DrawBitmapHead(ID2D1RenderTarget* dc, ID2D1Bitmap* bitmap, const D2D1_RECT_F& dest,
                                   float naturalWidth, float opacity) {
    if (!dc || !bitmap) return;
    const auto size = bitmap->GetPixelSize();
    if (!size.width || !size.height) return;
    const float destWidth = dest.right - dest.left;
    if (destWidth <= 0.0f) return;
    D2D1_RECT_F src{0.0f, 0.0f, static_cast<float>(size.width), static_cast<float>(size.height)};
    if (naturalWidth > 0.0f) {
        const float scale = static_cast<float>(size.width) / naturalWidth;
        src.right = std::min(static_cast<float>(size.width), std::max(1.0f, destWidth * scale));
    }
    dc->DrawBitmap(bitmap, dest, opacity, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR, &src);
}

// 绘制 5px 高的进度条：边框、噪点底、填充条与游标，严格对齐 gauge.css
// Draw the 5px-high gauge: border, noise back, fill bar and cursor, strictly aligned with gauge.css
void OverlayAssets::DrawGauge(
    ID2D1RenderTarget* dc,
    const D2D1_RECT_F& dest,
    float progress,
    ID2D1SolidColorBrush* fillBrush,
    ID2D1SolidColorBrush* borderBrush,
    ID2D1SolidColorBrush* backBrush,
    float rangeStart,
    bool dualThumb
) {
    if (!dc) return;
    (void)fillBrush;
    (void)backBrush;
    // 进度收敛到 [0,1]
    // Clamp progress into [0, 1]
    progress = std::clamp(progress, 0.0f, 1.0f);
    rangeStart = std::clamp(rangeStart, 0.0f, progress);

    const float w = dest.right - dest.left;
    if (w <= 0.0f) return;

    // 严格对齐 gauge.css：.common-gauge-bar-wrap height:5px; .common-gauge-bar-back border:1px solid #6c6c6c (border-box)
    // [GameCSS] gauge.css: strictly align .common-gauge-bar-wrap height:5px; .common-gauge-bar-back border:1px solid #6c6c6c (border-box)
    // 像素对齐避免半像素模糊
    // Pixel-align to avoid half-pixel blur
    const float left   = std::floor(dest.left);
    const float right  = std::floor(dest.right);
    const float top    = std::floor(dest.top);
    const float bottom = top + 5.0f;
    const D2D1_RECT_F outer = D2D1::RectF(left, top, right, bottom);
    const D2D1_RECT_F inner = D2D1::RectF(left + 1.0f, top + 1.0f, right - 1.0f, bottom - 1.0f);
    if (borderBrush) dc->FillRectangle(outer, borderBrush);
    DrawTiled(dc, SpriteId::Tile_Noise_GaugeBack, inner, 1.0f);

    // .common-gauge-bar-front：#f3f0e1 噪点填充
    // [GameCSS] gauge.css: .common-gauge-bar-front fill #f3f0e1 with noise overlay
    if (progress > rangeStart) {
        // 填充宽度按进度取整，避免半像素边缘
        // Floor the fill width by progress to avoid half-pixel edges
        // [GameCSS] gauge.css:15-17：区间端点复用普通滑块填充规则，零宽区间保持为空。
        // [GameCSS] gauge.css:15-17: range endpoints share the single-slider fill rule; an empty interval stays empty.
        const float fillStart = std::floor((inner.right - inner.left) * rangeStart);
        const float fillEnd = std::floor((inner.right - inner.left) * progress);
        if (fillEnd > fillStart) {
            const D2D1_RECT_F front = D2D1::RectF(inner.left + fillStart, inner.top, inner.left + fillEnd, inner.bottom);
            if (fillBrush) dc->FillRectangle(front, fillBrush);
            DrawTiled(dc, SpriteId::Pattern_Noise01, front, 0.16f);
        }
    }

    // .common-slider-gauge-bar-sub-tip：cd_common_slider_cursor00 11x19，垂直居中于 5px 轨
    // [GameCSS] gauge.css: .common-slider-gauge-bar-sub-tip uses cd_common_slider_cursor00 11x19, vertically centered on the 5px track
    // 游标水平位置跟随进度，垂直方向向上偏移 7px 以居中于 5px 轨道
    // Cursor x follows progress; shifted up 7px to center on the 5px track
    const float cx = std::floor(left + (right - left) * progress);
    const float cursorTop = std::floor(top - 7.0f);
    // [GameCSS] selection.css:42 .common-slider-gauge-bar-sub-tip：两个端点均以 11×19 原尺寸、全不透明绘制。
    // [GameCSS] selection.css:42 .common-slider-gauge-bar-sub-tip: draw both endpoints at the native 11x19 size and full opacity.
    const float startX = std::floor(left + (right - left) * rangeStart);
    if (dualThumb && startX != cx)
        DrawSprite(dc, SpriteId::Common00_SliderCursor, D2D1::RectF(startX - 5.0f, cursorTop, startX + 6.0f, cursorTop + 19.0f), 1.0f);
    DrawSprite(dc, SpriteId::Common00_SliderCursor, D2D1::RectF(cx - 5.0f, cursorTop, cx + 6.0f, cursorTop + 19.0f), 1.0f);
}

} // namespace cmm
