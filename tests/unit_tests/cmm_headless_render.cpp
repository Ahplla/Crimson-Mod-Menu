#include "cmm_headless_render.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// 本文件：无设备的参考光栅器实现 —— 逐个实例复刻 cmm_gpu_draw.cpp 里那段 HLSL 的顶点与像素逻辑，
// 覆盖率用解析距离计算，因此结果与着色器的边缘处理一致，只有纹理亚像素过滤与光栅化归属规则属于近似。
// This file: the device-less reference rasterizer — for every instance it repeats the vertex and pixel logic of
// the HLSL in cmm_gpu_draw.cpp, deriving coverage from an analytic distance so the edge treatment matches the
// shaders. Only texture sub-texel filtering and the rasterizer fill rule are approximations.

namespace cmm::test {
namespace {

using rendering::GpuDrawBatch;

constexpr unsigned kAtlasWidth = GpuDrawBatch::AtlasWidth;
constexpr unsigned kAtlasHeight = GpuDrawBatch::AtlasHeight;
constexpr unsigned kUiAtlasWidth = GpuDrawBatch::UiAtlasWidth;
constexpr unsigned kUiAtlasHeight = GpuDrawBatch::UiAtlasHeight;

// 着色器里写死的半像素常量，kind 3 用它把 UV 夹进图集块内部。
// The hard-coded half texel from the shader; kind 3 uses it to keep UV inside the atlas block.
constexpr float kHalfTexel = 0.5f / 2048.0f;

struct Rgba {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
};

float Lerp(float left, float right, float t) noexcept { return left + (right - left) * t; }

float Saturate(float value) noexcept { return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value); }

std::uint8_t Quantize(float value) noexcept {
    const auto scaled = std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f);
    return static_cast<std::uint8_t>(scaled);
}

// 线性过滤 + CLAMP 寻址：与 D3D11_FILTER_MIN_MAG_MIP_LINEAR 搭配 TEXTURE_ADDRESS_CLAMP 的结果一致。
// 图集是预乘 BGRA，因此返回的分量顺序与着色器的 float4 相同，只是取 texel 时做了 BGRA 到 RGBA 的重排。
// Linear filtering with CLAMP addressing, matching D3D11_FILTER_MIN_MAG_MIP_LINEAR with TEXTURE_ADDRESS_CLAMP.
// The atlas is premultiplied BGRA, so the returned channels line up with the shader's float4 while the texel
// fetch performs the BGRA to RGBA swizzle.
Rgba SampleLinear(const std::vector<std::uint8_t>& texture, unsigned width, unsigned height, float u,
                  float v) noexcept {
    Rgba texel{};
    if (texture.empty() || !width || !height) return texel;
    // D3D 的过滤坐标：uv 乘以尺寸再减半像素得到纹素空间坐标。
    // D3D filtering coordinates: multiply uv by the size and subtract half a texel to reach texel space.
    const float fx = u * float(width) - 0.5f;
    const float fy = v * float(height) - 0.5f;
    const float baseX = std::floor(fx);
    const float baseY = std::floor(fy);
    const float tx = fx - baseX;
    const float ty = fy - baseY;
    const auto fetch = [&](long x, long y, int channel) {
        const auto cx = std::clamp(x, 0L, static_cast<long>(width) - 1);
        const auto cy = std::clamp(y, 0L, static_cast<long>(height) - 1);
        return float(texture[(static_cast<std::size_t>(cy) * width + static_cast<std::size_t>(cx)) * 4 +
                             static_cast<std::size_t>(channel)]) / 255.0f;
    };
    const auto x0 = static_cast<long>(baseX);
    const auto x1 = x0 + 1;
    const auto y0 = static_cast<long>(baseY);
    const auto y1 = y0 + 1;
    // 通道 0 是蓝、1 是绿、2 是红、3 是 alpha。
    // Channels are 0 blue, 1 green, 2 red and 3 alpha.
    float sample[4]{};
    for (int channel = 0; channel < 4; ++channel) {
        const float top = Lerp(fetch(x0, y0, channel), fetch(x1, y0, channel), tx);
        const float bottom = Lerp(fetch(x0, y1, channel), fetch(x1, y1, channel), tx);
        sample[channel] = Lerp(top, bottom, ty);
    }
    texel.b = sample[0];
    texel.g = sample[1];
    texel.r = sample[2];
    texel.a = sample[3];
    return texel;
}

// 顶点阶段：四个象限角按照着色器的 uv 约定换算成设备坐标，kind 2 与 kind 0/1 的外扩也在这里完成。
// Vertex stage: map the four corner UVs to device coordinates the way the shader does, including the outward
// padding of kind 2 and kinds 0/1.
void QuadCorners(const GpuDrawBatch::Instance& item, float cornersX[4], float cornersY[4]) noexcept {
    const float left = item.bounds[0];
    const float top = item.bounds[1];
    const float right = item.bounds[2];
    const float bottom = item.bounds[3];
    const float kind = item.params[0];
    const float stroke = item.params[1];
    static constexpr float kU[4] = {0.0f, 1.0f, 1.0f, 0.0f};
    static constexpr float kV[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    if (kind == 2.0f) {
        // 线段：沿轴向前后各留 1 像素加半个线宽，垂直方向外扩半个线宽加 1 像素。
        // A segment pads a stroke's half width plus one pixel along the axis and across it.
        const float deltaX = right - left;
        const float deltaY = bottom - top;
        const float length = std::sqrt(deltaX * deltaX + deltaY * deltaY);
        const float axisX = length > 0.0001f ? deltaX / length : 1.0f;
        const float axisY = length > 0.0001f ? deltaY / length : 0.0f;
        const float pad = stroke * 0.5f + 1.0f;
        for (int i = 0; i < 4; ++i) {
            const float along = Lerp(-pad, length + pad, kU[i]);
            const float across = Lerp(-pad, pad, kV[i]);
            cornersX[i] = left + axisX * along - axisY * across;
            cornersY[i] = top + axisY * along + axisX * across;
        }
        return;
    }
    if (kind < 2.0f) {
        const float pad = 1.0f + stroke * 0.5f;
        for (int i = 0; i < 4; ++i) {
            cornersX[i] = Lerp(left - pad, right + pad, kU[i]);
            cornersY[i] = Lerp(top - pad, bottom + pad, kV[i]);
        }
        return;
    }
    // 图像、字形、渐变与界面位图不做外扩：像素中心落在包围框内才着色，与着色器一样是硬边。
    // Images, glyphs, gradients and UI bitmaps are not padded: a pixel is shaded only when its centre falls
    // inside the box, which is the shader's hard edge.
    for (int i = 0; i < 4; ++i) {
        cornersX[i] = Lerp(left, right, kU[i]);
        cornersY[i] = Lerp(top, bottom, kV[i]);
    }
}

// 光栅化归属：像素中心落在凸多边形内才算覆盖，落在边上时按 D3D 的左上规则只归属一侧，
// 于是两个共享对角线的三角形不会把同一像素混合两次。这是与硬件之间唯一可能逐像素不同的地方。
// Rasterization ownership: a pixel is covered when its centre lies inside the convex polygon, and a centre on
// an edge follows D3D's top-left rule so two triangles sharing a diagonal never blend one pixel twice. This is
// the only place where the output can differ from the hardware pixel by pixel.
bool InsideConvex(const float* px, const float* py, unsigned count, float x, float y) noexcept {
    // 有向面积定方向；退化多边形覆盖不到像素。
    // The signed area fixes the direction; a degenerate polygon covers no pixel.
    float twiceArea = 0.0f;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned next = (i + 1) % count;
        twiceArea += px[i] * py[next] - px[next] * py[i];
    }
    if (std::fabs(twiceArea) <= 1.0e-6f) return false;
    const float orientation = twiceArea > 0.0f ? 1.0f : -1.0f;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned next = (i + 1) % count;
        const float edgeX = (px[next] - px[i]) * orientation;
        const float edgeY = (py[next] - py[i]) * orientation;
        const float edge = edgeX * (y - py[i]) - edgeY * (x - px[i]);
        if (edge > 0.0f) continue;
        if (edge < 0.0f) return false;
        // 边上的像素：顶边（从左往右）与左边（从下往上）归属本图元，其余交给相邻图元。
        // A pixel exactly on an edge belongs to this primitive only on a top edge (left to right) or a left
        // edge (bottom to top); every other edge leaves it to the neighbour.
        const bool topEdge = edgeY == 0.0f && edgeX > 0.0f;
        const bool leftEdge = edgeX == 0.0f && edgeY < 0.0f;
        if (!topEdge && !leftEdge) return false;
    }
    return true;
}

// 着色器里的 sRGB 到线性转换：0.04045 以下按 12.92 线性缩放，以上按 2.4 幂次。
// The shader's sRGB to linear conversion: a 12.92 linear scale below 0.04045 and a 2.4 power above it.
float LinearSrgb(float value) noexcept {
    if (!(value > 0.0f)) return 0.0f;
    if (value <= 0.04045f) return value / 12.92f;
    return std::pow((value + 0.055f) / 1.055f, 2.4f);
}

} // namespace

void HeadlessTarget::Resize(unsigned width, unsigned height) {
    width_ = width;
    height_ = height;
    pixels_.assign(static_cast<std::size_t>(width) * height * 4, 0);
}

void HeadlessTarget::Clear(std::uint8_t b, std::uint8_t g, std::uint8_t r, std::uint8_t a) {
    for (std::size_t i = 0; i + 3 < pixels_.size(); i += 4) {
        pixels_[i] = b;
        pixels_[i + 1] = g;
        pixels_[i + 2] = r;
        pixels_[i + 3] = a;
    }
}

bool HeadlessTarget::Sample(unsigned x, unsigned y, std::uint8_t out[4]) const {
    if (!out || x >= width_ || y >= height_) return false;
    const auto offset = (static_cast<std::size_t>(y) * width_ + x) * 4;
    std::memcpy(out, pixels_.data() + offset, 4);
    return true;
}

bool HeadlessTarget::Draw(const rendering::GpuDrawBatch& batch, float sdrWhiteNits) {
    if (!width_ || !height_ || pixels_.empty()) return false;
    const auto& atlas = batch.Atlas();
    const auto& uiAtlas = batch.UiAtlas();
    const float white = sdrWhiteNits;
    for (const auto& item : batch.Instances()) {
        const float kind = item.params[0];
        const float stroke = item.params[1];
        const float radius = item.params[2];
        // 裁剪：着色器只在右边界大于左边界时判定，且用像素中心与裁剪框比较。
        // Clipping: the shader only tests when the right edge exceeds the left one, comparing pixel centres
        // against the clip box.
        const bool clipped = item.clip[2] > item.clip[0];
        Rgba baseColor{item.color[0], item.color[1], item.color[2], item.color[3]};

        // 像素着色器：返回预乘的源颜色，裁剪与白点映射已在其中处理。
        // Pixel shader: return the premultiplied source colour with clipping and white-point mapping applied.
        const auto shade = [&](float x, float y, Rgba& out) {
            Rgba color = baseColor;
            if (kind == 7.0f) {
                // 三角形：三条边的有向距离取最小者为内部深度，1 像素解析边缘换成覆盖率。
                // Triangle: the smallest signed edge distance is the interior depth, and an analytic one pixel
                // edge turns it into coverage.
                const float ax = item.bounds[0];
                const float ay = item.bounds[1];
                const float bx = item.bounds[2];
                const float by = item.bounds[3];
                const float cx = item.params[1];
                const float cy = item.params[2];
                const float abX = bx - ax;
                const float abY = by - ay;
                const float bcX = cx - bx;
                const float bcY = cy - by;
                const float caX = ax - cx;
                const float caY = ay - cy;
                const float twiceArea = abX * bcY - abY * bcX;
                float coverage = 0.0f;
                if (std::fabs(twiceArea) > 0.0001f) {
                    const float orientation = twiceArea > 0.0f ? 1.0f : -1.0f;
                    const float d0 = (abX * (y - ay) - abY * (x - ax)) * orientation /
                                     (std::max)(std::sqrt(abX * abX + abY * abY), 0.0001f);
                    const float d1 = (bcX * (y - by) - bcY * (x - bx)) * orientation /
                                     (std::max)(std::sqrt(bcX * bcX + bcY * bcY), 0.0001f);
                    const float d2 = (caX * (y - cy) - caY * (x - cx)) * orientation /
                                     (std::max)(std::sqrt(caX * caX + caY * caY), 0.0001f);
                    coverage = Saturate(0.5f + (std::min)(d0, (std::min)(d1, d2)));
                }
                color.a *= coverage;
            } else if (kind == 6.0f) {
                // 常驻界面位图：按目标框归一化取 uv，反预乘后乘着色，alpha 取纹理 alpha 乘着色 alpha。
                // A resident UI bitmap: normalised uv over the destination box, un-premultiplied then tinted,
                // with the texture alpha multiplied into the tint alpha.
                const float spanX = item.bounds[2] - item.bounds[0];
                const float spanY = item.bounds[3] - item.bounds[1];
                if (std::fabs(spanX) <= 1.0e-6f || std::fabs(spanY) <= 1.0e-6f) return false;
                const float tx = (x - item.bounds[0]) / spanX;
                const float ty = (y - item.bounds[1]) / spanY;
                const auto texel = SampleLinear(uiAtlas, kUiAtlasWidth, kUiAtlasHeight,
                                                Lerp(item.texture[0], item.texture[2], tx),
                                                Lerp(item.texture[1], item.texture[3], ty));
                const float alpha = (std::max)(texel.a, 0.00001f);
                color.r = texel.r / alpha * item.color[0];
                color.g = texel.g / alpha * item.color[1];
                color.b = texel.b / alpha * item.color[2];
                color.a = texel.a * item.color[3];
            } else if (kind == 5.0f) {
                // 两色线性渐变：末端颜色存在 uvRect 里，params.z 选择轴向。
                // Two-stop linear gradient: the second stop lives in uvRect and params.z selects the axis.
                const float spanX = item.bounds[2] - item.bounds[0];
                const float spanY = item.bounds[3] - item.bounds[1];
                const float t = item.params[2] > 0.5f
                    ? Saturate((y - item.bounds[1]) / (std::max)(spanY, 0.0001f))
                    : Saturate((x - item.bounds[0]) / (std::max)(spanX, 0.0001f));
                color.r = Lerp(item.color[0], item.texture[0], t);
                color.g = Lerp(item.color[1], item.texture[1], t);
                color.b = Lerp(item.color[2], item.texture[2], t);
                color.a = Lerp(item.color[3], item.texture[3], t);
            } else if (kind >= 3.0f) {
                // 图集图像（kind 3）与字形（kind 4）共用字形图集；kind 3 把 uv 夹进块内部以避免取到邻居。
                // Atlas images (kind 3) and glyphs (kind 4) share the glyph atlas; kind 3 clamps uv inside the
                // block so a neighbour texel can never be reached.
                const float spanX = item.bounds[2] - item.bounds[0];
                const float spanY = item.bounds[3] - item.bounds[1];
                if (std::fabs(spanX) <= 1.0e-6f || std::fabs(spanY) <= 1.0e-6f) return false;
                const float tx = (x - item.bounds[0]) / spanX;
                const float ty = (y - item.bounds[1]) / spanY;
                float u = Lerp(item.texture[0], item.texture[2], tx);
                float v = Lerp(item.texture[1], item.texture[3], ty);
                if (kind == 3.0f) {
                    u = std::clamp(u, item.texture[0] + kHalfTexel, item.texture[2] - kHalfTexel);
                    v = std::clamp(v, item.texture[1] + kHalfTexel, item.texture[3] - kHalfTexel);
                }
                const auto texel = SampleLinear(atlas, kAtlasWidth, kAtlasHeight, u, v);
                if (kind == 4.0f) {
                    color.a *= texel.a;
                } else {
                    const float alpha = (std::max)(texel.a, 0.00001f);
                    color.r = texel.r / alpha;
                    color.g = texel.g / alpha;
                    color.b = texel.b / alpha;
                    color.a = texel.a;
                }
            } else {
                // 距离场：kind 0 圆角矩形、kind 1 椭圆、kind 2 线段，边缘都是解析抗锯齿。
                // Signed distance: kind 0 rounded rectangle, kind 1 ellipse and kind 2 segment, all with an
                // analytic antialiased edge.
                float distance = 0.0f;
                if (kind == 2.0f) {
                    const float segmentX = item.bounds[2] - item.bounds[0];
                    const float segmentY = item.bounds[3] - item.bounds[1];
                    const float dx = x - item.bounds[0];
                    const float dy = y - item.bounds[1];
                    const float projection =
                        Saturate((dx * segmentX + dy * segmentY) /
                                 (std::max)(segmentX * segmentX + segmentY * segmentY, 0.00001f));
                    const float ox = dx - segmentX * projection;
                    const float oy = dy - segmentY * projection;
                    distance = std::sqrt(ox * ox + oy * oy);
                } else {
                    const float halfWidth = (item.bounds[2] - item.bounds[0]) * 0.5f;
                    const float halfHeight = (item.bounds[3] - item.bounds[1]) * 0.5f;
                    if (std::fabs(halfWidth) <= 1.0e-6f || std::fabs(halfHeight) <= 1.0e-6f) return false;
                    const float dx = std::fabs(x - (item.bounds[0] + halfWidth));
                    const float dy = std::fabs(y - (item.bounds[1] + halfHeight));
                    if (kind == 1.0f) {
                        const float kx = dx / halfWidth;
                        const float ky = dy / halfHeight;
                        const float k = std::sqrt(kx * kx + ky * ky);
                        distance = (k - 1.0f) * (std::min)(halfWidth, halfHeight);
                    } else {
                        const float qx = dx - halfWidth + radius;
                        const float qy = dy - halfHeight + radius;
                        const float outsideX = (std::max)(qx, 0.0f);
                        const float outsideY = (std::max)(qy, 0.0f);
                        distance = std::sqrt(outsideX * outsideX + outsideY * outsideY) +
                                   (std::min)((std::max)(qx, qy), 0.0f) - radius;
                    }
                }
                color.a *= Saturate(0.5f - (stroke > 0.0f ? std::fabs(distance) - stroke * 0.5f : distance));
            }
            if (white > 0.0f) {
                // HDR 白点映射与着色器一致：先转线性再按白点缩放。
                // HDR white-point mapping as in the shader: convert to linear first, then scale by the white level.
                const float scale = white / 80.0f;
                color.r = LinearSrgb(color.r) * scale;
                color.g = LinearSrgb(color.g) * scale;
                color.b = LinearSrgb(color.b) * scale;
            }
            // 输出保持预乘：rgb 乘 alpha。
            // The output stays premultiplied: rgb times alpha.
            out.b = color.b * color.a;
            out.g = color.g * color.a;
            out.r = color.r * color.a;
            out.a = color.a;
            return true;
        };

        // 源色叠加到目标：dst = src + dst * (1 - srcA)，与 ONE / INV_SRC_ALPHA 混合状态一致。
        // Source over destination: dst = src + dst * (1 - srcA), matching the ONE / INV_SRC_ALPHA blend state.
        const auto blend = [&](unsigned x, unsigned y, const Rgba& source) {
            auto* pixel = pixels_.data() + (static_cast<std::size_t>(y) * width_ + x) * 4;
            const float inverse = 1.0f - std::clamp(source.a, 0.0f, 1.0f);
            pixel[0] = Quantize(source.b + float(pixel[0]) / 255.0f * inverse);
            pixel[1] = Quantize(source.g + float(pixel[1]) / 255.0f * inverse);
            pixel[2] = Quantize(source.r + float(pixel[2]) / 255.0f * inverse);
            pixel[3] = Quantize(source.a + float(pixel[3]) / 255.0f * inverse);
        };

        if (kind == 7.0f) {
            // 三角形图元：第二个三角形在顶点阶段退化成一个点，因此只有第一个三角形覆盖像素。
            // Triangle primitive: the second triangle of six vertex calls collapses to a single point, so only
            // the first triangle covers pixels.
            const float px[3]{item.bounds[0], item.bounds[2], item.params[1]};
            const float py[3]{item.bounds[1], item.bounds[3], item.params[2]};
            const float minX = (std::min)(px[0], (std::min)(px[1], px[2]));
            const float maxX = (std::max)(px[0], (std::max)(px[1], px[2]));
            const float minY = (std::min)(py[0], (std::min)(py[1], py[2]));
            const float maxY = (std::max)(py[0], (std::max)(py[1], py[2]));
            const auto firstX = std::clamp(static_cast<long>(std::floor(minX)), 0L,
                                           static_cast<long>(width_) - 1);
            const auto lastX = std::clamp(static_cast<long>(std::ceil(maxX)), 0L,
                                          static_cast<long>(width_) - 1);
            const auto firstY = std::clamp(static_cast<long>(std::floor(minY)), 0L,
                                           static_cast<long>(height_) - 1);
            const auto lastY = std::clamp(static_cast<long>(std::ceil(maxY)), 0L,
                                          static_cast<long>(height_) - 1);
            for (long y = firstY; y <= lastY; ++y) {
                for (long x = firstX; x <= lastX; ++x) {
                    const float centreX = float(x) + 0.5f;
                    const float centreY = float(y) + 0.5f;
                    if (clipped && (centreX < item.clip[0] || centreY < item.clip[1] ||
                                    centreX >= item.clip[2] || centreY >= item.clip[3])) continue;
                    if (!InsideConvex(px, py, 3, centreX, centreY)) continue;
                    Rgba source{};
                    if (!shade(centreX, centreY, source)) continue;
                    blend(static_cast<unsigned>(x), static_cast<unsigned>(y), source);
                }
            }
            continue;
        }

        float cornersX[4]{};
        float cornersY[4]{};
        QuadCorners(item, cornersX, cornersY);
        float minX = cornersX[0];
        float maxX = cornersX[0];
        float minY = cornersY[0];
        float maxY = cornersY[0];
        for (int i = 1; i < 4; ++i) {
            minX = (std::min)(minX, cornersX[i]);
            maxX = (std::max)(maxX, cornersX[i]);
            minY = (std::min)(minY, cornersY[i]);
            maxY = (std::max)(maxY, cornersY[i]);
        }
        const auto firstX = std::clamp(static_cast<long>(std::floor(minX)), 0L, static_cast<long>(width_) - 1);
        const auto lastX = std::clamp(static_cast<long>(std::ceil(maxX)), 0L, static_cast<long>(width_) - 1);
        const auto firstY = std::clamp(static_cast<long>(std::floor(minY)), 0L, static_cast<long>(height_) - 1);
        const auto lastY = std::clamp(static_cast<long>(std::ceil(maxY)), 0L, static_cast<long>(height_) - 1);
        if (maxX < 0.0f || maxY < 0.0f || minX > float(width_) || minY > float(height_)) continue;
        for (long y = firstY; y <= lastY; ++y) {
            for (long x = firstX; x <= lastX; ++x) {
                const float centreX = float(x) + 0.5f;
                const float centreY = float(y) + 0.5f;
                if (clipped && (centreX < item.clip[0] || centreY < item.clip[1] ||
                                centreX >= item.clip[2] || centreY >= item.clip[3])) continue;
                if (!InsideConvex(cornersX, cornersY, 4, centreX, centreY)) continue;
                Rgba source{};
                if (!shade(centreX, centreY, source)) continue;
                blend(static_cast<unsigned>(x), static_cast<unsigned>(y), source);
            }
        }
    }
    return true;
}

namespace {

void PutBigEndian32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    out.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(value & 0xFFu));
}

std::uint32_t Crc32(const std::uint8_t* data, std::size_t length) {
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return crc ^ 0xFFFFFFFFu;
}

// 追加一个 PNG 数据块：长度 + 类型 + 数据 + CRC32，CRC 覆盖类型与数据。
// Append one PNG chunk: length, type, data and CRC32, with the CRC covering the type and the data.
void AppendChunk(std::vector<std::uint8_t>& out, const char* type, const std::uint8_t* data, std::size_t length) {
    PutBigEndian32(out, static_cast<std::uint32_t>(length));
    const auto typeStart = out.size();
    out.insert(out.end(), type, type + 4);
    if (length) out.insert(out.end(), data, data + length);
    const std::uint32_t crc = Crc32(out.data() + typeStart, length + 4);
    PutBigEndian32(out, crc);
}

} // namespace

bool WritePng(const char* path, const std::uint8_t* bgra, unsigned width, unsigned height, bool premultiplied) {
    if (!path || !bgra || !width || !height) return false;
    // 扫描线：每行一个滤波字节 0（不滤波），后接 RGBA 直通字节。
    // Scanlines: a filter byte of 0 (no filtering) followed by straight RGBA bytes for every row.
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(height) * (1 + static_cast<std::size_t>(width) * 4));
    for (unsigned y = 0; y < height; ++y) {
        raw.push_back(0);
        for (unsigned x = 0; x < width; ++x) {
            const std::uint8_t* pixel = bgra + (static_cast<std::size_t>(y) * width + x) * 4;
            std::uint8_t straight[3]{pixel[2], pixel[1], pixel[0]};
            if (!premultiplied) {
                // 反预乘：看图软件把 PNG 当作直通 alpha，预乘值会被看成偏暗。
                // Un-premultiply: viewers treat a PNG as straight alpha, so premultiplied values would read dark.
                const unsigned alpha = pixel[3];
                for (auto& channel : straight)
                    channel = alpha ? static_cast<std::uint8_t>((std::min)(255u, (channel * 255u + alpha / 2u) / alpha))
                                    : 0;
            }
            raw.push_back(straight[0]);
            raw.push_back(straight[1]);
            raw.push_back(straight[2]);
            raw.push_back(pixel[3]);
        }
    }
    // zlib 流：只使用 stored（不压缩）deflate 块，避免引入压缩器。
    // The zlib stream uses stored (uncompressed) deflate blocks so no compressor is needed.
    std::vector<std::uint8_t> zlib;
    zlib.push_back(0x78);
    zlib.push_back(0x01);
    std::size_t offset = 0;
    while (offset < raw.size()) {
        const std::size_t block = (std::min)(static_cast<std::size_t>(65535), raw.size() - offset);
        const bool last = offset + block == raw.size();
        zlib.push_back(last ? 1 : 0);
        zlib.push_back(static_cast<std::uint8_t>(block & 0xFFu));
        zlib.push_back(static_cast<std::uint8_t>((block >> 8) & 0xFFu));
        zlib.push_back(static_cast<std::uint8_t>(~block & 0xFFu));
        zlib.push_back(static_cast<std::uint8_t>((~block >> 8) & 0xFFu));
        zlib.insert(zlib.end(), raw.begin() + static_cast<std::ptrdiff_t>(offset),
                    raw.begin() + static_cast<std::ptrdiff_t>(offset + block));
        offset += block;
    }
    std::uint32_t sum1 = 1;
    std::uint32_t sum2 = 0;
    for (const std::uint8_t byte : raw) {
        sum1 = (sum1 + byte) % 65521u;
        sum2 = (sum2 + sum1) % 65521u;
    }
    PutBigEndian32(zlib, (sum2 << 16) | sum1);

    std::vector<std::uint8_t> png{0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    std::uint8_t header[13]{};
    header[0] = static_cast<std::uint8_t>((width >> 24) & 0xFFu);
    header[1] = static_cast<std::uint8_t>((width >> 16) & 0xFFu);
    header[2] = static_cast<std::uint8_t>((width >> 8) & 0xFFu);
    header[3] = static_cast<std::uint8_t>(width & 0xFFu);
    header[4] = static_cast<std::uint8_t>((height >> 24) & 0xFFu);
    header[5] = static_cast<std::uint8_t>((height >> 16) & 0xFFu);
    header[6] = static_cast<std::uint8_t>((height >> 8) & 0xFFu);
    header[7] = static_cast<std::uint8_t>(height & 0xFFu);
    header[8] = 8;    // 位深
    // Bit depth
    header[9] = 6;    // 颜色类型：RGBA
    // Colour type: RGBA
    header[10] = 0;   // 压缩方法：deflate
    // Compression method: deflate
    header[11] = 0;   // 滤波方法：自适应
    // Filter method: adaptive
    header[12] = 0;   // 交错：无
    // Interlacing: none
    AppendChunk(png, "IHDR", header, sizeof(header));
    AppendChunk(png, "IDAT", zlib.data(), zlib.size());
    AppendChunk(png, "IEND", nullptr, 0);

    FILE* file = nullptr;
    if (fopen_s(&file, path, "wb") != 0 || !file) return false;
    const bool written = std::fwrite(png.data(), 1, png.size(), file) == png.size();
    std::fclose(file);
    return written;
}

} // namespace cmm::test
bool HeadlessTarget::Draw(const rendering::GpuDrawBatch& batch, const std::vector<LayerGate>& gates,
                          const HeadlessTarget* gameFrame, float sdrWhiteNits) {
    if (!width_ || !height_ || pixels_.empty()) return false;
    if (named_.size() != rendering::SurfaceCount) named_.assign(rendering::SurfaceCount, Canvas{});

    FrameSources sources;
    sources.atlas = FromTexture(batch.Atlas(), kAtlasWidth, kAtlasHeight);
    sources.uiAtlas = FromTexture(batch.UiAtlas(), kUiAtlasWidth, kUiAtlasHeight);
    sources.named = &named_;
    sources.white = sdrWhiteNits;

    // 合成游戏画面：只在调用方确实提供时可用，声明了 includeGameFrame 的层与采样 @background 的实例都读它。
    // The synthetic game frame is available only when the caller supplies it; a layer declaring includeGameFrame
    // and an instance sampling @background both read it.
    Canvas background;
    if (gameFrame && gameFrame->Width() && gameFrame->Height()) {
        background.pixels = gameFrame->Pixels();
        background.width = gameFrame->Width();
        background.height = gameFrame->Height();
        sources.background = &background;
    }

    SurfaceView target{pixels_.data(), width_, height_, 0.0f, 0.0f};
    const auto& instances = batch.Instances();
    const auto& runs = batch.Runs();
    const auto viewOf = [](Canvas& canvas) {
        return SurfaceView{canvas.pixels.data(), canvas.width, canvas.height, canvas.originX, canvas.originY};
    };

    // 没有分段记录的批次（例如只有实例的旧录制）按整批直接绘制。
    // A batch with no runs, such as a bare instance list, draws straight through in instance order.
    if (runs.empty()) {
        DrawInstances(target, instances, 0, static_cast<unsigned>(instances.size()), sources,
                      rendering::SurfaceNoSource, skippedInstances_);
        return true;
    }

    // 层入栈时建立暂存区域，出栈时按滤镜链与不透明度合成回父目标。
    // A layer push opens its scratch region and the pop composites it back onto the parent through the filter
    // chain and the layer opacity.
    struct OpenLayer {
        unsigned layer = 0;
        Canvas canvas;
        float region[4]{};
        const LayerGate* gate = nullptr;
    };
    std::vector<OpenLayer> open;
    const auto gateFor = [&gates](unsigned layer) -> const LayerGate* {
        for (const auto& gate : gates)
            if (gate.layer == layer) return &gate;
        return nullptr;
    };

    for (const auto& run : runs) {
        if (run.kind == GpuDrawBatch::Run::Kind::Clear) {
            // 清屏分段：空区域表示整张表面，颜色为直通 alpha，落到缓冲上要预乘。
            // A clear run: an empty region means the whole surface and the colour is straight alpha, which is
            // premultiplied on the way into the buffer.
            Canvas* canvas = nullptr;
            if (run.target == rendering::SurfaceTarget) {
                for (std::size_t i = 0; i + 3 < pixels_.size(); i += 4) {
                    pixels_[i] = Quantize(run.color[2]);
                    pixels_[i + 1] = Quantize(run.color[1]);
                    pixels_[i + 2] = Quantize(run.color[0]);
                    pixels_[i + 3] = Quantize(run.color[3]);
                }
                continue;
            }
            if (run.target < named_.size()) {
                canvas = &named_[run.target];
                if (canvas->pixels.empty()) ResetCanvas(*canvas, width_, height_, 0.0f, 0.0f);
                std::fill(canvas->pixels.begin(), canvas->pixels.end(), 0);
                const std::uint8_t b = Quantize(run.color[2]);
                const std::uint8_t g = Quantize(run.color[1]);
                const std::uint8_t r = Quantize(run.color[0]);
                const std::uint8_t a = Quantize(run.color[3]);
                for (std::size_t i = 0; i + 3 < canvas->pixels.size(); i += 4) {
                    canvas->pixels[i] = b;
                    canvas->pixels[i + 1] = g;
                    canvas->pixels[i + 2] = r;
                    canvas->pixels[i + 3] = a;
                }
            }
            continue;
        }
        if (run.kind == GpuDrawBatch::Run::Kind::LayerPush) {
            OpenLayer layer;
            layer.layer = run.layer;
            layer.gate = gateFor(run.layer);
            // 有效区域在录制期已与裁剪求交并按半径膨胀，这里只再与设备边界求交。
            // The effective region was already intersected with the clip and inflated by the radius while
            // recording, so only the device bounds are applied here.
            layer.region[0] = std::clamp(std::floor(run.region[0]), 0.0f, float(width_));
            layer.region[1] = std::clamp(std::floor(run.region[1]), 0.0f, float(height_));
            layer.region[2] = std::clamp(std::ceil(run.region[2]), 0.0f, float(width_));
            layer.region[3] = std::clamp(std::ceil(run.region[3]), 0.0f, float(height_));
            const auto layerWidth = static_cast<unsigned>((std::max)(layer.region[2] - layer.region[0], 0.0f));
            const auto layerHeight = static_cast<unsigned>((std::max)(layer.region[3] - layer.region[1], 0.0f));
            ResetCanvas(layer.canvas, layerWidth, layerHeight, layer.region[0], layer.region[1]);
            // 声明了游戏画面的层以合成游戏画面为底：这一层就是画面局部被滤镜处理的结果。
            // A layer that declares the game frame starts from the synthetic game frame, so the layer is the
            // locally filtered game image.
            if (layer.gate && layer.gate->params.includeGameFrame && sources.background) {
                for (unsigned y = 0; y < layer.canvas.height; ++y) {
                    for (unsigned x = 0; x < layer.canvas.width; ++x) {
                        const float u = (layer.canvas.originX + float(x) + 0.5f) /
                                        float((std::max)(sources.background->width, 1u));
                        const float v = (layer.canvas.originY + float(y) + 0.5f) /
                                        float((std::max)(sources.background->height, 1u));
                        const Rgba texel = SampleLinear(
                            SampleSurface{sources.background->pixels.data(), sources.background->width,
                                          sources.background->height},
                            u, v, EdgeRule::Clamp);
                        auto* pixel = layer.canvas.pixels.data() +
                                      (static_cast<std::size_t>(y) * layer.canvas.width + x) * 4;
                        pixel[0] = Quantize(texel.b);
                        pixel[1] = Quantize(texel.g);
                        pixel[2] = Quantize(texel.r);
                        pixel[3] = Quantize(texel.a);
                    }
                }
            }
            open.push_back(std::move(layer));
            continue;
        }
        if (run.kind == GpuDrawBatch::Run::Kind::LayerPop) {
            if (open.empty()) continue;
            OpenLayer layer = std::move(open.back());
            open.pop_back();
            SurfaceView parent = open.empty() ? target : viewOf(open.back().canvas);
            // 没有层描述的层按无滤镜直通合成，并计入未解析计数，避免把缺滤镜的图像当成基准。
            // A layer without a description composites straight through and counts as unresolved, so an image
            // missing its filter chain is never mistaken for a baseline.
            if (!layer.gate) {
                ++unresolvedLayers_;
                CompositeLayer(parent, layer.canvas, layer.region[0], layer.region[1], layer.region[2],
                               layer.region[3], 1.0f);
                continue;
            }
            // 边缘规则跟随层的来源：自有内容用镜像，游戏画面源用夹取。
            // The edge rule follows the layer's source: mirrored for its own content and clamped for the game
            // frame.
            const EdgeRule rule = layer.gate->params.includeGameFrame ? EdgeRule::Clamp : EdgeRule::Mirror;
            for (unsigned i = 0; i < layer.gate->params.filterCount; ++i) {
                const auto& filter = layer.gate->params.filters[i];
                if (filter.kind == rendering::LayerFilterKind::Blur) {
                    BlurCanvas(layer.canvas, filter.radius, rule);
                } else if (filter.kind == rendering::LayerFilterKind::Shadow) {
                    Canvas
