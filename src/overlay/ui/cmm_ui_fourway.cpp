#include "cmm_ui_fourway.h"

#include "cmm_ui_webp.h"

namespace cmm::ui::shader {

bool FourWayBorderRenderer::Initialize(HMODULE module, int resourceId) {
    Reset();
    if (!module) return false;
    const auto resource = FindResourceW(module, MAKEINTRESOURCEW(resourceId), RT_RCDATA);
    if (!resource) return false;
    const DWORD size = SizeofResource(module, resource);
    const auto loaded = LoadResource(module, resource);
    auto* bytes = loaded ? static_cast<BYTE*>(LockResource(loaded)) : nullptr;
    if (!bytes || !size) return false;
    // [GameCSS] gamecommon.css:958-959；[GameMaterial] uimaterialparameters.xml:2：完整 material_noise_common，sRGB=false，仅取绿色。
    // [GameCSS] gamecommon.css:958-959; [GameMaterial] uimaterialparameters.xml:2: full material_noise_common, sRGB=false, green channel only.
    // 内嵌素材是 WebP，直接由仓库内的 libwebp 解码为直通 alpha BGRA，只保留绿色通道。
    // The embedded asset is WebP, decoded straight to straight-alpha BGRA by the vendored libwebp; only green is kept.
    std::uint32_t width = 0, height = 0;
    std::vector<std::uint8_t> pixels;
    if (!DecodeWebpBgra(bytes, size, width, height, pixels)) return false;
    if (width != 1024 || height != 1024) return false;
    m_green.resize(std::size_t(width) * height);
    for (std::size_t i = 0; i < m_green.size(); ++i) m_green[i] = pixels[i * 4 + 1];
    m_noiseWidth = width;
    m_noiseHeight = height;
    return true;
}

void FourWayBorderRenderer::Reset() {
    for (auto& cached : m_cache) cached = CachedBorder{};
    m_green.clear();
    m_noiseWidth = m_noiseHeight = 0;
    m_clock = m_surfaceBuildCount = 0;
}

bool FourWayBorderRenderer::Draw(gfx::Surface* dc, const gfx::Rect& bounds,
                                 float instanceOpacity, const FourWayMaskParams& params) {
    if (!dc || m_green.empty()) return false;
    // 变换由绘制目标持有：world 把逻辑坐标映射到设备空间，绘制位图前需要临时复位再还原。
    // The drawing target owns the transform: world maps logical coordinates to device space and is reset and
    // restored around the bitmap draw.
    const gfx::Matrix world = dc->GetTransform();
    float dpiX = 96.0f, dpiY = 96.0f;
    dc->GetDpi(&dpiX, &dpiY);
    // 缓冲尺寸直接取绘制目标宽度与高度；缩放后已在设备像素空间。
    // The buffer size comes straight from the drawing target's width and height, which are already device pixels.
    if (!dc->Width() || !dc->Height() || dpiX <= 0.0f || dpiY <= 0.0f) return false;
    const float bufferWidth = static_cast<float>(dc->Width());
    const float bufferHeight = static_cast<float>(dc->Height());
    const auto physical = world * gfx::Matrix::Scale(dpiX / 96.0f, dpiY / 96.0f);
    // 四个角映射后取轴对齐包围盒：位图只能按轴对齐四边形提交。
    // Map the four corners and take the axis-aligned box; a bitmap can only be submitted as an axis-aligned quad.
    const std::array<gfx::Point, 4> corners{{
        physical.Apply(bounds.left, bounds.top),
        physical.Apply(bounds.right, bounds.top),
        physical.Apply(bounds.right, bounds.bottom),
        physical.Apply(bounds.left, bounds.bottom)
    }};
    float left = corners[0].x, top = corners[0].y, right = left, bottom = top;
    for (const auto& p : corners) {
        left = std::min(left, p.x); top = std::min(top, p.y);
        right = std::max(right, p.x); bottom = std::max(bottom, p.y);
    }
    const auto screenBounds = gfx::MakeRect(left, top, right, bottom);
    left = std::clamp(std::floor(left) - 1.0f, 0.0f, bufferWidth);
    top = std::clamp(std::floor(top) - 1.0f, 0.0f, bufferHeight);
    right = std::clamp(std::ceil(right) + 1.0f, 0.0f, bufferWidth);
    bottom = std::clamp(std::ceil(bottom) + 1.0f, 0.0f, bufferHeight);
    if (right <= left || bottom <= top) return true;
    const UINT width = static_cast<UINT>(right - left), height = static_cast<UINT>(bottom - top);
    const std::array<float, 14> key{{bounds.left, bounds.top, bounds.right, bounds.bottom,
        world.m11, world.m12, world.m21, world.m22, world.dx, world.dy,
        bufferWidth, bufferHeight, dpiX, dpiY}};
    auto slot = std::find_if(m_cache.begin(), m_cache.end(), [&](const auto& entry) {
        return entry.valid && entry.target == dc && entry.geometryKey == key;
    });
    if (slot == m_cache.end()) slot = std::min_element(m_cache.begin(), m_cache.end(),
        [](const auto& a, const auto& b) { return a.used < b.used; });
    auto& cached = *slot;
    cached.used = ++m_clock;
    if (!cached.valid || cached.target != dc || cached.width != width || cached.height != height ||
        cached.coveragePixels.size() != std::size_t(width) * height ||
        cached.pixels.size() != std::size_t(width) * height * 4u) {
        cached.valid = false;
        cached.target = dc;
        cached.width = width; cached.height = height;
        ++m_surfaceBuildCount;
        cached.coveragePixels.assign(std::size_t(width) * height, 0u);
        cached.pixels.assign(std::size_t(width) * height * 4u, 0u);
        cached.coverageValues.assign(std::size_t(width) * height, 0.0f);
        cached.removal.assign(std::size_t(width) * height, 0.0f);
    }
    const bool geometryChanged = !cached.valid || key != cached.geometryKey;
    const bool styleChanged = geometryChanged || !(params == cached.params);
    if (geometryChanged) {
        // [GameCSS] templatecommon.css:1514；[GameDXIL] fourway.dxil.txt:1632-1668：常规等比视口使用原生 2px AA，不能用全覆盖描边替代。
        // [GameCSS] templatecommon.css:1514; [GameDXIL] fourway.dxil.txt:1632-1668: use native 2px AA for the uniform viewport, not a fully covered stroke.
        const bool nativeCoverage = physical.m12 == 0.0f && physical.m21 == 0.0f && physical.m11 > 0.0f &&
            physical.m11 == physical.m22 && bounds.right - bounds.left >= 4.0f && bounds.bottom - bounds.top >= 4.0f;
        if (nativeCoverage) {
            for (UINT y = 0; y < height; ++y) for (UINT x = 0; x < width; ++x) {
                const auto i = std::size_t(y) * width + x;
                const float coverage = SampleNativeFocusBorderCoverage(
                    screenBounds, left + x + 0.5f, top + y + 0.5f, physical.m11);
                cached.coveragePixels[i] = static_cast<std::uint8_t>(
                    std::lround(std::clamp(coverage, 0.0f, 1.0f) * 255.0f));
            }
        } else {
            // 非等比、旋转与微小节点：CPU 解析求覆盖率，替代此前的离屏描边栅格化。
            // Nonuniform, rotated and tiny nodes evaluate coverage analytically on the CPU instead of rasterizing
            // an offscreen stroke.
            const auto strokeCentre = gfx::MakeRect(bounds.left + 2.0f, bounds.top + 2.0f,
                                                   bounds.right - 2.0f, bounds.bottom - 2.0f);
            for (UINT y = 0; y < height; ++y) for (UINT x = 0; x < width; ++x) {
                const auto i = std::size_t(y) * width + x;
                const float coverage = SampleTransformedFocusBorderCoverage(
                    physical, strokeCentre, left + x + 0.5f, top + y + 0.5f);
                cached.coveragePixels[i] = static_cast<std::uint8_t>(std::lround(coverage * 255.0f));
            }
        }
        // 两条路径共用同一份 8 位覆盖率缓冲，精度与此前的离屏 8 位描边表面一致。
        // Both paths share one 8-bit coverage buffer, matching the precision of the previous offscreen 8-bit
        // stroke surface.
        for (std::size_t i = 0; i < cached.coverageValues.size(); ++i)
            cached.coverageValues[i] = cached.coveragePixels[i] / 255.0f;
    }
    if (styleChanged) {
        // [GameCSS] gamecommon.css:960 _useScreenUV:1；[DXIL] fourway.dxil.txt:2748-2752：使用完整 buffer 像素中心，不减逻辑容器原点。
        // [GameCSS] gamecommon.css:960 _useScreenUV:1; [DXIL] fourway.dxil.txt:2748-2752: use full-buffer pixel centers without subtracting the logical container origin.
        for (UINT y = 0; y < height; ++y) for (UINT x = 0; x < width; ++x) {
            const auto i = std::size_t(y) * width + x;
            cached.removal[i] = cached.coverageValues[i] > 0.0f ? SampleFourWayRemoval(Noise(),
                (left + x + 0.5f) / bufferWidth, (top + y + 0.5f) / bufferHeight, params) : 0.0f;
        }
        for (std::size_t i = 0; i < cached.removal.size(); ++i) {
            // 合成时把实例透明度固定为 1，实际透明度在绘制位图时一次乘算；淡入淡出因此不再重建位图。
            // Compose with the instance opacity pinned to 1 and apply the real opacity once when the bitmap is
            // drawn, so fades never rebuild it.
            const float a = ComposeFourWayAlpha(cached.coverageValues[i],
                1.0f, cached.removal[i], params.originalMaskRatio);
            // [GameCSS] templatecommon.css:1514 #f9d598；最终结果仅预乘一次，不再额外乘动画透明度。
            // [GameCSS] templatecommon.css:1514 #f9d598; premultiply the final result once, without multiplying animation opacity again.
            cached.pixels[i * 4] = static_cast<std::uint8_t>(std::lround(152.0f * a));
            cached.pixels[i * 4 + 1] = static_cast<std::uint8_t>(std::lround(213.0f * a));
            cached.pixels[i * 4 + 2] = static_cast<std::uint8_t>(std::lround(249.0f * a));
            cached.pixels[i * 4 + 3] = static_cast<std::uint8_t>(std::lround(255.0f * a));
        }
        Microsoft::WRL::ComPtr<gfx::Bitmap> composed;
        if (!dc->CreateBitmapFromPixels(cached.pixels.data(), width, height, width * 4u,
                                        composed.GetAddressOf())) {
            cached.valid = false;
            return false;
        }
        cached.output = composed;
        cached.geometryKey = key; cached.params = params; cached.valid = true;
    }
    if (!cached.output) return false;
    dc->SetTransform(gfx::Matrix::Identity());
    // 位图已在设备像素空间合成，按 96 DPI 口径换回逻辑坐标后以单位变换绘制。
    // The bitmap is composed in device pixels, so it maps back to logical coordinates at 96 DPI and draws under
    // the identity transform.
    const auto dest = gfx::MakeRect(left * 96.0f / dpiX, top * 96.0f / dpiY,
                                right * 96.0f / dpiX, bottom * 96.0f / dpiY);
    dc->DrawBitmap(cached.output.Get(), dest, EncodeNativeOpacity(instanceOpacity));
    dc->SetTransform(world);
    return true;
}

}
