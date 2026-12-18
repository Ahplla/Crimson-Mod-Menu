#include "cmm_headless_render.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <limits>

// 本文件：无设备的参考光栅器实现 —— 逐个实例复刻 cmm_gpu_draw.cpp 里那段 HLSL 的顶点与像素逻辑，
// 覆盖率用解析距离计算；图层解析路径复刻暂存区域、两遍可分离模糊、投影与按层不透明度合成，
// 并遵守四条边缘与采样规则：自有内容镜像、游戏画面源夹取、区域与裁剪及设备求交、全程预乘。
// 与硬件之间的差别只出现在纹理亚像素过滤、光栅化归属规则与中间缓冲的 8 位取整上。
// This file: the device-less reference rasterizer — for every instance it repeats the vertex and pixel logic of
// the HLSL in cmm_gpu_draw.cpp with coverage derived from an analytic distance, and the layer resolution path
// repeats the scratch region, the two-pass separable blur, the drop shadow, the colour matrix and tint, and
// composition at the layer's opacity while keeping four edge and sampling rules: mirroring for own content,
// clamping for a game-frame
// source, intersecting the region with the clip and the device, and staying premultiplied throughout. The
// differences from the hardware are confined to texture sub-texel filtering, the rasterizer fill rule and the
// 8-bit rounding of intermediate buffers.

namespace cmm::test {
namespace {

using rendering::GpuDrawBatch;

constexpr unsigned kAtlasWidth = GpuDrawBatch::AtlasWidth;
constexpr unsigned kAtlasHeight = GpuDrawBatch::AtlasHeight;
constexpr unsigned kUiAtlasWidth = GpuDrawBatch::UiAtlasWidth;
constexpr unsigned kUiAtlasHeight = GpuDrawBatch::UiAtlasHeight;
// 界面图集每一切片的字节数：切片像素在批次向量中按片首尾相接，与宿主 cmm_gpu_draw.cpp 的 kUiSliceBytes 一致。
// Byte size of one UI atlas slice: slice pixels sit back to back in the batch vector, matching the host's
// kUiSliceBytes in cmm_gpu_draw.cpp.
constexpr size_t kUiSliceBytes = size_t(kUiAtlasWidth) * kUiAtlasHeight * 4;

// 着色器里写死的半像素常量，kind 3 用它把 UV 夹进图集块内部。
// The hard-coded half texel from the shader; kind 3 uses it to keep UV inside the atlas block.
constexpr float kHalfTexel = 0.5f / 2048.0f;

// 与宿主一致的滤镜链上限。
// The filter chain cap, matching the host's.
constexpr unsigned kMaxLayerFilters = 3;

struct Rgba {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 0.0f;
};

// 可写的预乘 BGRA 画布视图：暂存区域只覆盖有效区域，因此带上设备坐标原点。
// A writable premultiplied BGRA canvas view: a scratch region covers only the effective area, so it carries a
// device coordinate origin.
struct SurfaceView {
    std::uint8_t* pixels = nullptr;
    unsigned width = 0;
    unsigned height = 0;
    float originX = 0.0f;
    float originY = 0.0f;
};

// 只读的预乘 BGRA 表面：线性过滤采样，寻址规则由调用方给出。
// A read-only premultiplied BGRA surface sampled with linear filtering, with the addressing rule from the
// caller.
struct SampleSurface {
    const std::uint8_t* pixels = nullptr;
    unsigned width = 0;
    unsigned height = 0;
};

float Lerp(float left, float right, float t) noexcept { return left + (right - left) * t; }

float Saturate(float value) noexcept { return value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value); }

// 与着色器 GradientAmount 逐字对应：mode 0 轴向、1 线性方向、2 径向、3 锥形，angle 是弧度。
// Verbatim counterpart of the shader's GradientAmount: mode 0 axis, 1 directional linear, 2 radial, 3 conic,
// with the angle in radians.
float GradientAmount(float x, float y, const float bounds[4], float mode, float angle, float axis) noexcept {
    const float spanX = (std::max)(bounds[2] - bounds[0], 0.0001f);
    const float spanY = (std::max)(bounds[3] - bounds[1], 0.0001f);
    const float u = (x - bounds[0]) / spanX;
    const float v = (y - bounds[1]) / spanY;
    if (mode == 0.0f) return axis > 0.5f ? Saturate(v) : Saturate(u);
    const float dirX = std::cos(angle);
    const float dirY = std::sin(angle);
    if (mode == 1.0f)
        return 0.5f + ((u - 0.5f) * dirX + (v - 0.5f) * dirY) / (std::fabs(dirX) + std::fabs(dirY));
    if (mode == 2.0f) {
        const float du = u - 0.5f;
        const float dv = v - 0.5f;
        return std::sqrt(du * du + dv * dv) * 2.0f;
    }
    const float t = (std::atan2(v - 0.5f, u - 0.5f) - angle) / 6.283185307f;
    return t - std::floor(t);
}

// 与着色器 TileGradient 逐字对应：tiling 0 夹取、1 重复、2 镜像。
// Verbatim counterpart of the shader's TileGradient: tiling 0 clamp, 1 repeat, 2 mirror.
float TileGradient(float t, float tiling, float scale, float offset) noexcept {
    if (tiling == 0.0f) return Saturate(t + offset);
    t = t * (scale > 0.0f ? scale : 1.0f) + offset;
    if (tiling == 2.0f) {
        const float half = t * 0.5f;
        return 1.0f - std::fabs((half - std::floor(half)) * 2.0f - 1.0f);
    }
    return t - std::floor(t);
}

std::uint8_t Quantize(float value) noexcept {
    const auto scaled = std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f);
    return static_cast<std::uint8_t>(scaled);
}

// 索引按边缘规则映射：镜像把越界下标折回画面内，夹取则贴住边缘像素。
// Map an index through the edge rule: mirroring folds an out-of-range index back inside and clamping sticks to
// the edge pixel.
long EdgeIndex(long value, long size, EdgeRule rule) noexcept {
    if (size <= 0) return 0;
    if (rule == EdgeRule::Clamp) return std::clamp(value, 0L, size - 1);
    if (size == 1) return 0;
    const long period = 2 * size;
    long folded = value % period;
    if (folded < 0) folded += period;
    return folded < size ? folded : period - 1 - folded;
}

// 读取一个纹素；越界下标按边缘规则折叠。通道顺序为蓝绿红 alpha（预乘）。
// Read one texel, folding an out-of-range index through the edge rule. Channels are premultiplied blue, green,
// red and alpha.
Rgba FetchTexel(const SampleSurface& surface, long x, long y, EdgeRule rule) noexcept {
    Rgba texel{};
    if (!surface.pixels || !surface.width || !surface.height) return texel;
    const long cx = EdgeIndex(x, static_cast<long>(surface.width), rule);
    const long cy = EdgeIndex(y, static_cast<long>(surface.height), rule);
    const auto* source =
        surface.pixels + (static_cast<std::size_t>(cy) * surface.width + static_cast<std::size_t>(cx)) * 4;
    texel.b = float(source[0]) / 255.0f;
    texel.g = float(source[1]) / 255.0f;
    texel.r = float(source[2]) / 255.0f;
    texel.a = float(source[3]) / 255.0f;
    return texel;
}

// 线性过滤采样：与 D3D11_FILTER_MIN_MAG_MIP_LINEAR 一致，寻址规则由调用方给出。
// Linear filtered sampling matching D3D11_FILTER_MIN_MAG_MIP_LINEAR, with the addressing rule from the caller.
Rgba SampleLinear(const SampleSurface& surface, float u, float v, EdgeRule rule) noexcept {
    Rgba texel{};
    if (!surface.pixels || !surface.width || !surface.height) return texel;
    // D3D 的过滤坐标：uv 乘以尺寸再减半像素得到纹素空间坐标。
    // D3D filtering coordinates: multiply uv by the size and subtract half a texel to reach texel space.
    const float fx = u * float(surface.width) - 0.5f;
    const float fy = v * float(surface.height) - 0.5f;
    const float baseX = std::floor(fx);
    const float baseY = std::floor(fy);
    const float tx = fx - baseX;
    const float ty = fy - baseY;
    const auto x0 = static_cast<long>(baseX);
    const auto y0 = static_cast<long>(baseY);
    const Rgba topLeft = FetchTexel(surface, x0, y0, rule);
    const Rgba topRight = FetchTexel(surface, x0 + 1, y0, rule);
    const Rgba bottomLeft = FetchTexel(surface, x0, y0 + 1, rule);
    const Rgba bottomRight = FetchTexel(surface, x0 + 1, y0 + 1, rule);
    texel.b = Lerp(Lerp(topLeft.b, topRight.b, tx), Lerp(bottomLeft.b, bottomRight.b, tx), ty);
    texel.g = Lerp(Lerp(topLeft.g, topRight.g, tx), Lerp(bottomLeft.g, bottomRight.g, tx), ty);
    texel.r = Lerp(Lerp(topLeft.r, topRight.r, tx), Lerp(bottomLeft.r, bottomRight.r, tx), ty);
    texel.a = Lerp(Lerp(topLeft.a, topRight.a, tx), Lerp(bottomLeft.a, bottomRight.a, tx), ty);
    return texel;
}

// 图集与界面图集的采样表面；图集是预乘 BGRA。
// Sampling surfaces for the atlases; both are premultiplied BGRA.
SampleSurface FromTexture(const std::vector<std::uint8_t>& texture, unsigned width, unsigned height) {
    return SampleSurface{texture.data(), width, height};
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
    // 图像、字形、渐变与界面位图都不做外扩：像素中心落在包围框内才着色，与着色器一样是硬边。
    // Images, glyphs, gradients and UI bitmaps are not padded: a pixel is shaded only when its centre falls
    // inside the box, which is the shader's hard edge.
    for (int i = 0; i < 4; ++i) {
        cornersX[i] = Lerp(left, right, kU[i]);
        cornersY[i] = Lerp(top, bottom, kV[i]);
    }
}

// 光栅化归属：像素中心落在凸多边形内才算覆盖，落在边上时按 D3D 的左上规则只归属一侧，
// 于是两个共享对角线的三角形不会把同一像素混合两次。这是与硬件之间可能逐像素不同的地方之一。
// Rasterization ownership: a pixel is covered when its centre lies inside the convex polygon, and a centre on
// an edge follows D3D's top-left rule so two triangles sharing a diagonal never blend one pixel twice. This is
// one of the places where the output can differ from the hardware pixel by pixel.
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

// 一次绘制所需的全部只读资源：字形图集、界面图集、合成游戏画面与白点。
// Every read-only resource one draw needs: the glyph atlas, the UI atlas, the synthetic game frame and the white
// point.
struct FrameSources {
    SampleSurface atlas{};
    SampleSurface uiAtlas{};
    // 界面图集纹理数组的切片存储：kind 6 位图实例按 sliceIndex 取对应切片；表面采样（哨兵实例）仍用上面的
    // uiAtlas，命名表面绘制时会整段替换它。
    // Slice storage of the UI atlas texture array: kind 6 bitmap instances take their slice through
    // sliceIndex; surface sampling (sentinel instances) still uses uiAtlas above, which named-surface draws
    // replace wholesale.
    const std::vector<std::uint8_t>* uiAtlasSlices = nullptr;
    unsigned uiAtlasSliceCount = 0;
    const HeadlessTarget::Canvas* background = nullptr;
    float white = 0.0f;
};

// 把一段实例画进画布；画布可以是主目标，也可以是只覆盖有效区域的暂存区域。
// Draw one stretch of instances into a canvas that is either the main target or a scratch region covering only
// the effective area.
void DrawInstances(const SurfaceView& canvas, const std::vector<GpuDrawBatch::Instance>& instances,
                   const std::vector<GpuDrawBatch::ClipDescriptor>& clipDescriptors,
                   const std::vector<cmm::rendering::Point>& clipPathVertices, unsigned first,
                   unsigned count, const FrameSources& sources, unsigned& skipped) {
    if (!canvas.pixels || !canvas.width || !canvas.height) return;
    for (unsigned index = first; index < first + count && index < instances.size(); ++index) {
        const auto& item = instances[index];
        const float kind = item.params[0];
        // 只复刻已明确实现的实例类型；着色器日后新增的类型整条跳过并计数，绝不按相邻分支猜着色。
        // Only explicitly implemented instance kinds are reproduced; a future shader kind is skipped and counted
        // instead of being shaded through a neighbouring branch.
        if (!(kind == 0.0f || kind == 1.0f || kind == 2.0f || kind == 3.0f || kind == 4.0f || kind == 5.0f ||
              kind == 6.0f || kind == 7.0f || kind == 8.0f || kind == 9.0f || kind == 10.0f)) {
            ++skipped;
            continue;
        }
        const float stroke = item.params[1];
        const float radius = item.params[2];
        // gradientEnabled 的最高位携带抗锯齿标记，与着色器一致：置位时所有解析抗锯齿改为硬边。
        // The top bit of gradientEnabled carries the antialias flag, as in the shader: when set, all analytical
        // AA becomes hard-edged.
        const bool aliased = (item.gradientEnabled & 0x80000000u) != 0;
        // 裁剪：着色器只在右边界大于左边界时判定，且用像素中心与裁剪框比较。
        // Clipping: the shader only tests when the right edge exceeds the left one, comparing pixel centres
        // against the clip box.
        const bool clipped = item.clip[2] > item.clip[0];
        Rgba baseColor{item.color[0], item.color[1], item.color[2], item.color[3]};

        // 像素着色器：返回预乘的源颜色，裁剪与白点映射已在其中处理。
        // Pixel shader: return the premultiplied source colour with clipping and white-point mapping applied.
        const auto shade = [&](float x, float y, Rgba& out) {
            Rgba color = baseColor;
            if (kind == 7.0f || kind == 8.0f) {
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
                    // 与着色器一致：抗锯齿标记置位时按硬边取覆盖率，否则走 1 像素解析边缘。
                    // As in the shader: with the antialias flag set the coverage is a hard edge, otherwise the
                    // analytic one-pixel edge applies.
                    const float edgeDepth = (std::min)(d0, (std::min)(d1, d2));
                    coverage = aliased ? (edgeDepth >= 0.0f ? 1.0f : 0.0f) : Saturate(0.5f + edgeDepth);
                }
                if (kind == 8.0f && coverage > 0.0f && std::fabs(twiceArea) > 0.0001f) {
                    const float w1 = ((x - ax) * (cy - ay) - (y - ay) * (cx - ax)) / twiceArea;
                    const float w2 = ((bx - ax) * (y - ay) - (by - ay) * (x - ax)) / twiceArea;
                    const float w0 = 1.0f - w1 - w2;
                    const Rgba vertex{
                        item.color[0] * w0 + item.color1[0] * w1 + item.color2[0] * w2,
                        item.color[1] * w0 + item.color1[1] * w1 + item.color2[1] * w2,
                        item.color[2] * w0 + item.color1[2] * w1 + item.color2[2] * w2,
                        item.color[3] * w0 + item.color1[3] * w1 + item.color2[3] * w2};
                    const float u = item.meshUv0[0] * w0 + item.meshUv1[0] * w1 + item.meshUv2[0] * w2;
                    const float v = item.meshUv0[1] * w0 + item.meshUv1[1] * w1 + item.meshUv2[1] * w2;
                    const Rgba texel = SampleLinear(sources.atlas, u, v, EdgeRule::Clamp);
                    color.r = texel.r / (std::max)(texel.a, 0.00001f) * vertex.r;
                    color.g = texel.g / (std::max)(texel.a, 0.00001f) * vertex.g;
                    color.b = texel.b / (std::max)(texel.a, 0.00001f) * vertex.b;
                    color.a = texel.a * vertex.a * coverage;
                } else if (kind == 7.0f && (item.gradientEnabled & 1u) != 0) {
                    // 带形状渐变的三角形：与着色器一致，先在取色范围上求渐变因子并与第二色标插值，
                    // 覆盖率最后乘进 alpha。
                    // A triangle carrying a shape gradient: as in the shader, the factor comes from the sampling
                    // range and lerps to the second stop, and coverage multiplies into alpha last.
                    const float t = TileGradient(
                        GradientAmount(x, y, item.gradientBounds, item.uvBasis[0], item.uvBasis[1],
                                       item.gradientAxis),
                        item.gradientTiling, item.gradientScale, item.gradientOffset);
                    color.r = Lerp(item.color[0], item.color2[0], t);
                    color.g = Lerp(item.color[1], item.color2[1], t);
                    color.b = Lerp(item.color[2], item.color2[2], t);
                    color.a = Lerp(item.color[3], item.color2[3], t) * coverage;
                } else {
                    color.a *= coverage;
                }
            } else if (kind == 9.0f || kind == 10.0f) {
                // 单遍路径实例：与着色器一致 —— 填充（kind 9）用非零环绕判定内部再取到折线的最小距离，
                // 描边（kind 10）取到各线段的最小距离减半宽；顶点偏移与点数借 texture.xy，
                // 顶点与裁剪路径共用同一份 clipPathVertices。
                // A single-pass path instance: as in the shader — a fill (kind 9) tests nonzero winding and
                // takes the minimum distance to the polyline, a stroke (kind 10) takes the minimum distance
                // to the segments minus half the width; the vertex offset and count ride in texture.xy and
                // the vertices share the same clipPathVertices buffer as clip paths.
                const unsigned start = static_cast<unsigned>(item.texture[0] + 0.5f);
                const unsigned vertexCount = static_cast<unsigned>(item.texture[1] + 0.5f);
                if (vertexCount < 2 || start + vertexCount > clipPathVertices.size()) return false;
                float distanceSquared = std::numeric_limits<float>::max();
                float signedDistance = 0.0f;
                if (kind == 9.0f) {
                    int winding = 0;
                    for (unsigned vertex = 0, previous = vertexCount - 1; vertex < vertexCount; previous = vertex++) {
                        const auto& a = clipPathVertices[start + previous];
                        const auto& b = clipPathVertices[start + vertex];
                        const float dx = b.x - a.x, dy = b.y - a.y;
                        const float lengthSquared = (std::max)(dx * dx + dy * dy, 1.0e-6f);
                        const float t = Saturate(((x - a.x) * dx + (y - a.y) * dy) / lengthSquared);
                        const float px = x - (a.x + t * dx), py = y - (a.y + t * dy);
                        distanceSquared = (std::min)(distanceSquared, px * px + py * py);
                        const float cross = dx * (y - a.y) - dy * (x - a.x);
                        if (a.y <= y) {
                            if (b.y > y && cross > 0.0f) ++winding;
                        } else if (b.y <= y && cross < 0.0f) --winding;
                    }
                    signedDistance = (winding != 0 ? -1.0f : 1.0f) * std::sqrt(distanceSquared);
                } else {
                    const unsigned edgeCount = item.params[2] > 0.5f ? vertexCount : vertexCount - 1;
                    for (unsigned edge = 0; edge < edgeCount; ++edge) {
                        const auto& a = clipPathVertices[start + edge];
                        const auto& b = clipPathVertices[start + (edge + 1) % vertexCount];
                        const float dx = b.x - a.x, dy = b.y - a.y;
                        const float px0 = x - a.x, py0 = y - a.y;
                        const float t = Saturate((px0 * dx + py0 * dy) /
                                                 (std::max)(dx * dx + dy * dy, 1.0e-5f));
                        const float px = px0 - dx * t, py = py0 - dy * t;
                        distanceSquared = (std::min)(distanceSquared, px * px + py * py);
                    }
                    signedDistance = std::sqrt(distanceSquared) - item.params[1] * 0.5f;
                }
                const float coverage =
                    aliased ? (signedDistance < 0.0f ? 1.0f : 0.0f) : Saturate(0.5f - signedDistance);
                if ((item.gradientEnabled & 1u) != 0) {
                    // 形状渐变：与着色器一致，先在取色范围上求渐变因子并与第二色标插值，覆盖率最后乘进 alpha。
                    // Shape gradient: as in the shader, the factor comes from the sampling range and lerps to
                    // the second stop, and coverage multiplies into alpha last.
                    const float t = TileGradient(
                        GradientAmount(x, y, item.gradientBounds, item.uvBasis[0], item.uvBasis[1],
                                       item.gradientAxis),
                        item.gradientTiling, item.gradientScale, item.gradientOffset);
                    color.r = Lerp(item.color[0], item.color2[0], t);
                    color.g = Lerp(item.color[1], item.color2[1], t);
                    color.b = Lerp(item.color[2], item.color2[2], t);
                    color.a = Lerp(item.color[3], item.color2[3], t);
                }
                color.a *= coverage;
            } else if (kind == 6.0f) {
                // 常驻界面位图：轴对齐时按目标框归一化取 uv；带基底时按平行四边形反解角点坐标。
                // A resident UI bitmap: an axis-aligned one normalises uv over the destination box, while one with
                // a basis inverts the parallelogram to recover the corner coordinates.
                float tx = 0.0f;
                float ty = 0.0f;
                const float basisUx = item.uvBasis[0];
                const float basisUy = item.uvBasis[1];
                const float basisVx = item.uvBasis[2];
                const float basisVy = item.uvBasis[3];
                if (basisUx * basisUx + basisUy * basisUy + basisVx * basisVx + basisVy * basisVy > 0.0f) {
                    // 与着色器一致：用 2x2 仿射的逆解出 (u,v)，越出 0..1 的像素不画。
                    // As in the shader: invert the 2x2 affine to solve (u,v) and drop anything outside 0..1.
                    const float dx = x - item.bounds[0];
                    const float dy = y - item.bounds[1];
                    const float determinant = basisUx * basisVy - basisUy * basisVx;
                    if (std::fabs(determinant) < 0.000001f) return false;
                    tx = (dx * basisVy - dy * basisVx) / determinant;
                    ty = (basisUx * dy - basisUy * dx) / determinant;
                    if (tx < 0.0f || tx > 1.0f || ty < 0.0f || ty > 1.0f) return false;
                } else {
                    const float spanX = item.bounds[2] - item.bounds[0];
                    const float spanY = item.bounds[3] - item.bounds[1];
                    if (std::fabs(spanX) <= 1.0e-6f || std::fabs(spanY) <= 1.0e-6f) return false;
                    tx = (x - item.bounds[0]) / spanX;
                    ty = (y - item.bounds[1]) / spanY;
                }
                const auto sampleAxis = [&](unsigned axis, float t) {
                    const float first = item.texture[axis];
                    const float last = item.texture[axis + 2];
                    return std::clamp(Lerp(first, last, t), first + item.color1[axis],
                                      last + item.color1[axis + 2]);
                };
                // 与着色器一致：哨兵实例采样每范围绑定的二维表面（sources.uiAtlas，命名表面绘制时已整段替换）；
                // 位图实例按 sliceIndex 取图集数组的对应切片，每片独立的 0..1 UV 空间。
                // As in the shader: sentinel instances sample the per-range 2D surface (sources.uiAtlas, already
                // replaced wholesale for named-surface draws); bitmap instances take their slice of the atlas
                // array through sliceIndex, each slice owning an independent 0..1 UV space.
                SampleSurface surface = sources.uiAtlas;
                if (item.sliceIndex != GpuDrawBatch::kUiSliceNone && sources.uiAtlasSlices &&
                    item.sliceIndex < sources.uiAtlasSliceCount) {
                    surface = SampleSurface{sources.uiAtlasSlices->data() + size_t(item.sliceIndex) * kUiSliceBytes,
                                            kUiAtlasWidth, kUiAtlasHeight};
                }
                const auto texel = SampleLinear(surface, sampleAxis(0, tx), sampleAxis(1, ty), EdgeRule::Clamp);
                const float alpha = (std::max)(texel.a, 0.00001f);
                color.r = texel.r / alpha * item.color[0];
                color.g = texel.g / alpha * item.color[1];
                color.b = texel.b / alpha * item.color[2];
                color.a = texel.a * item.color[3];
            } else if (kind == 5.0f) {
                // 两色渐变：末端颜色存在 uvRect 里；params.z 选择轴向，uvBasis 携带模式、角度与平铺编码
                // （见 GpuDrawBatch::AddGradient 的写入）。
                // Two-stop gradient: the second stop lives in uvRect; params.z selects the axis and uvBasis
                // carries the mode, angle and tiling encoding (see what GpuDrawBatch::AddGradient writes).
                float t = GradientAmount(x, y, item.bounds, item.uvBasis[0], item.uvBasis[1], item.params[2]);
                // 平铺编码与 AddGradient 写入一致：uvBasis.z 是带符号缩放（负值镜像、零表示夹取），
                // uvBasis.w 是偏移。
                // The tiling encoding matches what AddGradient writes: uvBasis.z is the signed scale (negative
                // mirrors, zero means clamp) and uvBasis.w is the offset.
                const float encoded = item.uvBasis[2];
                const float tiling = encoded == 0.0f ? 0.0f : (encoded < 0.0f ? 2.0f : 1.0f);
                t = TileGradient(t, tiling, std::fabs(encoded), item.uvBasis[3]);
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
                const auto texel = SampleLinear(sources.atlas, u, v, EdgeRule::Clamp);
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
                // 与着色器一致：有符号距离先按描边折算，再按抗锯齿标记在硬边与解析边缘之间分支。
                // As in the shader: the signed distance folds the stroke first, then branches between hard edge
                // and analytic edge on the antialias flag.
                const float signedDist = stroke > 0.0f ? std::fabs(distance) - stroke * 0.5f : distance;
                const float coverage = aliased ? (signedDist < 0.0f ? 1.0f : 0.0f) : Saturate(0.5f - signedDist);
                if ((item.gradientEnabled & 1u) != 0) {
                    // 形状渐变：与着色器一致，先在取色范围上求渐变因子并与第二色标插值，覆盖率最后乘进 alpha。
                    // Shape gradient: as in the shader, the factor comes from the sampling range and lerps to
                    // the second stop, and coverage multiplies into alpha last.
                    const float t = TileGradient(
                        GradientAmount(x, y, item.gradientBounds, item.uvBasis[0], item.uvBasis[1],
                                       item.gradientAxis),
                        item.gradientTiling, item.gradientScale, item.gradientOffset);
                    color.r = Lerp(item.color[0], item.color2[0], t);
                    color.g = Lerp(item.color[1], item.color2[1], t);
                    color.b = Lerp(item.color[2], item.color2[2], t);
                    color.a = Lerp(item.color[3], item.color2[3], t);
                }
                color.a *= coverage;
            }
            if (sources.white > 0.0f) {
                // HDR 白点映射与着色器一致：先转线性再按白点缩放。
                // HDR white-point mapping as in the shader: convert to linear first, then scale by the white level.
                const float scale = sources.white / 80.0f;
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

        // 混合公式使用预乘 alpha；其枚举序号与 CrimsonBlendMode 对齐。
        // Blend equations use premultiplied alpha, and their indices match CrimsonBlendMode.
        const auto blend = [&](unsigned x, unsigned y, const Rgba& source, unsigned mode) {
            auto* pixel = canvas.pixels + (static_cast<std::size_t>(y) * canvas.width + x) * 4;
            const float sourceAlpha = std::clamp(source.a, 0.0f, 1.0f);
            const float destinationAlpha = float(pixel[3]) / 255.0f;
            float sourceFactor = 1.0f;
            float destinationFactor = 1.0f - sourceAlpha;
            switch (mode) {
            case CRIMSON_BLEND_MULTIPLY:
            case CRIMSON_BLEND_SCREEN:
                for (unsigned channel = 0; channel < 3; ++channel) {
                    const float sourceValue = channel == 0 ? source.b : channel == 1 ? source.g : source.r;
                    const float destinationValue = float(pixel[channel]) / 255.0f;
                    const float value = mode == CRIMSON_BLEND_MULTIPLY
                        ? sourceValue * (1.0f - destinationAlpha) + destinationValue * (1.0f - sourceAlpha) +
                              sourceValue * destinationValue
                        : sourceValue + destinationValue - sourceValue * destinationValue;
                    pixel[channel] = Quantize(value);
                }
                pixel[3] = Quantize(sourceAlpha + destinationAlpha - sourceAlpha * destinationAlpha);
                return;
            case CRIMSON_BLEND_ADD:
                destinationFactor = 1.0f;
                break;
            case CRIMSON_BLEND_DST_OUT:
                sourceFactor = 0.0f;
                destinationFactor = 1.0f - sourceAlpha;
                break;
            case CRIMSON_BLEND_DST_IN:
                sourceFactor = 0.0f;
                destinationFactor = sourceAlpha;
                break;
            case CRIMSON_BLEND_SRC_IN:
                sourceFactor = destinationAlpha;
                destinationFactor = 0.0f;
                break;
            case CRIMSON_BLEND_CLEAR:
                sourceFactor = destinationFactor = 0.0f;
                break;
            case CRIMSON_BLEND_SRC:
                destinationFactor = 0.0f;
                break;
            case CRIMSON_BLEND_DST:
                sourceFactor = 0.0f;
                destinationFactor = 1.0f;
                break;
            case CRIMSON_BLEND_DST_OVER:
                sourceFactor = 1.0f - destinationAlpha;
                destinationFactor = 1.0f;
                break;
            case CRIMSON_BLEND_SRC_OUT:
                sourceFactor = 1.0f - destinationAlpha;
                destinationFactor = 0.0f;
                break;
            case CRIMSON_BLEND_SRC_ATOP:
                sourceFactor = destinationAlpha;
                destinationFactor = 1.0f - sourceAlpha;
                break;
            case CRIMSON_BLEND_DST_ATOP:
                sourceFactor = 1.0f - destinationAlpha;
                destinationFactor = sourceAlpha;
                break;
            case CRIMSON_BLEND_XOR:
                sourceFactor = 1.0f - destinationAlpha;
                destinationFactor = 1.0f - sourceAlpha;
                break;
            default:
                break;
            }
            const float sourceChannels[3]{source.b, source.g, source.r};
            for (unsigned channel = 0; channel < 3; ++channel)
                pixel[channel] = Quantize(sourceChannels[channel] * sourceFactor +
                                          float(pixel[channel]) / 255.0f * destinationFactor);
            pixel[3] = Quantize(sourceAlpha * sourceFactor + destinationAlpha * destinationFactor);
        };

        float cornersX[4]{};
        float cornersY[4]{};
        float minX = 0.0f, maxX = 0.0f, minY = 0.0f, maxY = 0.0f;
        unsigned vertices = 4;
        if (kind == 7.0f || kind == 8.0f) {
            // 三角形图元：第二个三角形在顶点阶段退化成一个点，因此只有第一个三角形覆盖像素。
            // Triangle primitive: the second triangle of six vertex calls collapses to a single point, so only
            // the first triangle covers pixels.
            cornersX[0] = item.bounds[0];
            cornersY[0] = item.bounds[1];
            cornersX[1] = item.bounds[2];
            cornersY[1] = item.bounds[3];
            cornersX[2] = item.params[1];
            cornersY[2] = item.params[2];
            minX = (std::min)(cornersX[0], (std::min)(cornersX[1], cornersX[2]));
            maxX = (std::max)(cornersX[0], (std::max)(cornersX[1], cornersX[2]));
            minY = (std::min)(cornersY[0], (std::min)(cornersY[1], cornersY[2]));
            maxY = (std::max)(cornersY[0], (std::max)(cornersY[1], cornersY[2]));
            vertices = 3;
        } else if (kind == 6.0f && (item.uvBasis[0] * item.uvBasis[0] + item.uvBasis[1] * item.uvBasis[1] +
                                    item.uvBasis[2] * item.uvBasis[2] + item.uvBasis[3] * item.uvBasis[3]) > 0.0f) {
            // 旋转位图的顶点阶段：每个角是原点加两条边向量的组合，因此旋转与错切都精确。
            // The vertex stage of a rotated bitmap: every corner is the origin plus a combination of the two edge
            // vectors, so rotation and shear are exact.
            cornersX[0] = item.bounds[0];
            cornersY[0] = item.bounds[1];
            cornersX[1] = item.bounds[0] + item.uvBasis[0];
            cornersY[1] = item.bounds[1] + item.uvBasis[1];
            cornersX[2] = item.bounds[0] + item.uvBasis[0] + item.uvBasis[2];
            cornersY[2] = item.bounds[1] + item.uvBasis[1] + item.uvBasis[3];
            cornersX[3] = item.bounds[0] + item.uvBasis[2];
            cornersY[3] = item.bounds[1] + item.uvBasis[3];
            minX = (std::min)((std::min)(cornersX[0], cornersX[1]), (std::min)(cornersX[2], cornersX[3]));
            maxX = (std::max)((std::max)(cornersX[0], cornersX[1]), (std::max)(cornersX[2], cornersX[3]));
            minY = (std::min)((std::min)(cornersY[0], cornersY[1]), (std::min)(cornersY[2], cornersY[3]));
            maxY = (std::max)((std::max)(cornersY[0], cornersY[1]), (std::max)(cornersY[2], cornersY[3]));
        } else {
            QuadCorners(item, cornersX, cornersY);
            minX = cornersX[0];
            maxX = cornersX[0];
            minY = cornersY[0];
            maxY = cornersY[0];
            for (int i = 1; i < 4; ++i) {
                minX = (std::min)(minX, cornersX[i]);
                maxX = (std::max)(maxX, cornersX[i]);
                minY = (std::min)(minY, cornersY[i]);
                maxY = (std::max)(maxY, cornersY[i]);
            }
        }
        // 覆盖循环：设备坐标用于着色与裁剪，画布坐标用于写入，两者只差画布原点。
        // The coverage loop: device coordinates drive shading and clipping while canvas coordinates drive the
        // store, and the two differ only by the canvas origin.
        const long firstX = (std::max)(static_cast<long>(std::floor(minX - canvas.originX)), 0L);
        const long lastX = (std::min)(static_cast<long>(std::ceil(maxX - canvas.originX)),
                                      static_cast<long>(canvas.width) - 1);
        const long firstY = (std::max)(static_cast<long>(std::floor(minY - canvas.originY)), 0L);
        const long lastY = (std::min)(static_cast<long>(std::ceil(maxY - canvas.originY)),
                                      static_cast<long>(canvas.height) - 1);
        if (lastX < firstX || lastY < firstY) continue;
        for (long y = firstY; y <= lastY; ++y) {
            for (long x = firstX; x <= lastX; ++x) {
                const float centreX = float(x) + canvas.originX + 0.5f;
                const float centreY = float(y) + canvas.originY + 0.5f;
                if (clipped && (centreX < item.clip[0] || centreY < item.clip[1] ||
                                centreX >= item.clip[2] || centreY >= item.clip[3])) continue;
                bool insideShapeClips = true;
                float shapeClipCoverage = 1.0f;
                for (unsigned clipIndex = 0; clipIndex < item.clipDescriptorCount; ++clipIndex) {
                    if (item.clipDescriptorIndices[clipIndex] >= clipDescriptors.size()) {
                        insideShapeClips = false;
                        break;
                    }
                    const auto& descriptor = clipDescriptors[item.clipDescriptorIndices[clipIndex]];
                    float distanceToEdge = 0.0f;
                    if (descriptor.kind == 1) {
                        const float radiusX = (descriptor.bounds[2] - descriptor.bounds[0]) * 0.5f;
                        const float radiusY = (descriptor.bounds[3] - descriptor.bounds[1]) * 0.5f;
                        if (radiusX <= 0.0f || radiusY <= 0.0f) { insideShapeClips = false; break; }
                        const float nx = (centreX - (descriptor.bounds[0] + radiusX)) / radiusX;
                        const float ny = (centreY - (descriptor.bounds[1] + radiusY)) / radiusY;
                        distanceToEdge = (std::sqrt(nx * nx + ny * ny) - 1.0f) *
                                         (std::min)(radiusX, radiusY);
                    } else {
                        const unsigned vertexCount = descriptor.pathCount;
                        if (vertexCount < 3 || descriptor.pathOffset + vertexCount > clipPathVertices.size()) {
                            insideShapeClips = false;
                            break;
                        }
                        bool inside = false;
                        float distanceSquared = std::numeric_limits<float>::max();
                        for (unsigned vertex = 0, previous = vertexCount - 1; vertex < vertexCount; previous = vertex++) {
                            const auto& a = clipPathVertices[descriptor.pathOffset + previous];
                            const auto& b = clipPathVertices[descriptor.pathOffset + vertex];
                            const float dx = b.x - a.x, dy = b.y - a.y;
                            const float lengthSquared = (std::max)(dx * dx + dy * dy, 1.0e-6f);
                            const float t = Saturate(((centreX - a.x) * dx + (centreY - a.y) * dy) / lengthSquared);
                            const float px = centreX - (a.x + t * dx), py = centreY - (a.y + t * dy);
                            distanceSquared = (std::min)(distanceSquared, px * px + py * py);
                            if ((a.y > centreY) != (b.y > centreY) &&
                                centreX < dx * (centreY - a.y) / dy + a.x) inside = !inside;
                        }
                        distanceToEdge = std::sqrt(distanceSquared) * (inside ? -1.0f : 1.0f);
                    }
                    // 与着色器一致：抗锯齿标记置位时形状裁剪也走硬边，不累积解析覆盖率。
                    // As in the shader: with the antialias flag set, shape clips are hard-edged too and
                    // accumulate no analytic coverage.
                    if (aliased) {
                        if (distanceToEdge > 0.0f) { insideShapeClips = false; break; }
                    } else {
                        if (distanceToEdge > 0.5f) { insideShapeClips = false; break; }
                        shapeClipCoverage *= Saturate(0.5f - distanceToEdge);
                    }
                }
                if (!insideShapeClips) continue;
                if (!InsideConvex(cornersX, cornersY, vertices, centreX, centreY)) continue;
                Rgba source{};
                if (!shade(centreX, centreY, source)) continue;
                source.r *= shapeClipCoverage;
                source.g *= shapeClipCoverage;
                source.b *= shapeClipCoverage;
                source.a *= shapeClipCoverage;
                blend(static_cast<unsigned>(x), static_cast<unsigned>(y), source,
                      static_cast<unsigned>(std::clamp(item.params[3], 0.0f, float(CRIMSON_BLEND_MAX))));
            }
        }
    }
}

// 高斯核：半径取 3 sigma，权重按 sigma = blurRadius * 0.5 计算，与宿主的计划一致。
// The Gaussian kernel: the radius is 3 sigma with sigma = blurRadius * 0.5, matching the host's plan.
std::vector<float> GaussianKernel(float sigma) {
    std::vector<float> kernel;
    if (!(sigma > 0.0f)) return kernel;
    const int taps = (std::max)(1, static_cast<int>(std::ceil(3.0f * sigma)));
    kernel.resize(static_cast<std::size_t>(taps) * 2 + 1);
    float total = 0.0f;
    for (int i = -taps; i <= taps; ++i) {
        const float weight = std::exp(-float(i * i) / (2.0f * sigma * sigma));
        kernel[static_cast<std::size_t>(i + taps)] = weight;
        total += weight;
    }
    for (auto& weight : kernel) weight /= total;
    return kernel;
}

// 两遍可分离模糊：先横向再一次纵向，中间结果与生产一致地停在 8 位预乘缓冲上。
// Two-pass separable blur: horizontal first and vertical second, with the intermediate result stopping at the
// 8-bit premultiplied buffer just as production does.
void BlurCanvas(HeadlessTarget::Canvas& canvas, float blurRadius, EdgeRule rule) {
    const std::vector<float> kernel = GaussianKernel(blurRadius * 0.5f);
    if (kernel.empty() || !canvas.width || !canvas.height) return;
    const int taps = static_cast<int>(kernel.size() / 2);
    const SampleSurface source{canvas.pixels.data(), canvas.width, canvas.height};
    std::vector<std::uint8_t> horizontal(canvas.pixels.size(), 0);
    const SampleSurface intermediate{horizontal.data(), canvas.width, canvas.height};
    for (long y = 0; y < static_cast<long>(canvas.height); ++y) {
        for (long x = 0; x < static_cast<long>(canvas.width); ++x) {
            float b = 0.0f, g = 0.0f, r = 0.0f, a = 0.0f;
            for (int t = -taps; t <= taps; ++t) {
                const float weight = kernel[static_cast<std::size_t>(t + taps)];
                const Rgba texel = FetchTexel(source, x + t, y, rule);
                b += texel.b * weight;
                g += texel.g * weight;
                r += texel.r * weight;
                a += texel.a * weight;
            }
            auto* pixel = horizontal.data() + (static_cast<std::size_t>(y) * canvas.width + x) * 4;
            pixel[0] = Quantize(b);
            pixel[1] = Quantize(g);
            pixel[2] = Quantize(r);
            pixel[3] = Quantize(a);
        }
    }
    for (long y = 0; y < static_cast<long>(canvas.height); ++y) {
        for (long x = 0; x < static_cast<long>(canvas.width); ++x) {
            float b = 0.0f, g = 0.0f, r = 0.0f, a = 0.0f;
            for (int t = -taps; t <= taps; ++t) {
                const float weight = kernel[static_cast<std::size_t>(t + taps)];
                const Rgba texel = FetchTexel(intermediate, x, y + t, rule);
                b += texel.b * weight;
                g += texel.g * weight;
                r += texel.r * weight;
                a += texel.a * weight;
            }
            auto* pixel = canvas.pixels.data() + (static_cast<std::size_t>(y) * canvas.width + x) * 4;
            pixel[0] = Quantize(b);
            pixel[1] = Quantize(g);
            pixel[2] = Quantize(r);
            pixel[3] = Quantize(a);
        }
    }
}

// 双线性读取画布上的一个位置（像素中心在 i + 0.5），用于把投影按小数偏移取样。
// Bilinear read of one canvas position (pixel centres sit at i + 0.5), used to sample the shadow at a fractional
// offset.
Rgba FetchBilinear(const HeadlessTarget::Canvas& canvas, float x, float y) noexcept {
    Rgba texel{};
    if (!canvas.width || !canvas.height || canvas.pixels.empty()) return texel;
    const SampleSurface surface{canvas.pixels.data(), canvas.width, canvas.height};
    const float fx = x - 0.5f;
    const float fy = y - 0.5f;
    const float baseX = std::floor(fx);
    const float baseY = std::floor(fy);
    const float tx = fx - baseX;
    const float ty = fy - baseY;
    const auto x0 = static_cast<long>(baseX);
    const auto y0 = static_cast<long>(baseY);
    const Rgba topLeft = FetchTexel(surface, x0, y0, EdgeRule::Clamp);
    const Rgba topRight = FetchTexel(surface, x0 + 1, y0, EdgeRule::Clamp);
    const Rgba bottomLeft = FetchTexel(surface, x0, y0 + 1, EdgeRule::Clamp);
    const Rgba bottomRight = FetchTexel(surface, x0 + 1, y0 + 1, EdgeRule::Clamp);
    texel.b = Lerp(Lerp(topLeft.b, topRight.b, tx), Lerp(bottomLeft.b, bottomRight.b, tx), ty);
    texel.g = Lerp(Lerp(topLeft.g, topRight.g, tx), Lerp(bottomLeft.g, bottomRight.g, tx), ty);
    texel.r = Lerp(Lerp(topLeft.r, topRight.r, tx), Lerp(bottomLeft.r, bottomRight.r, tx), ty);
    texel.a = Lerp(Lerp(topLeft.a, topRight.a, tx), Lerp(bottomLeft.a, bottomRight.a, tx), ty);
    return texel;
}

// 投影：把内容的 alpha 模糊后按投影色预乘，再按偏移放置；结果作为一层垫在内容之下。
// Drop shadow: blur the content's alpha, premultiply it by the shadow colour and shift it by the offset; the
// result is laid under the content.
void BuildShadow(const HeadlessTarget::Canvas& content, HeadlessTarget::Canvas& shadow, float blurRadius,
                 float offsetX, float offsetY, const float color[4], EdgeRule rule) {
    // 只保留 alpha 通道再模糊，颜色由投影色给出。
    // Keep only the alpha channel through the blur and take the colour from the shadow tint.
    HeadlessTarget::Canvas alpha = content;
    for (std::size_t i = 0; i + 3 < alpha.pixels.size(); i += 4) {
        alpha.pixels[i] = 0;
        alpha.pixels[i + 1] = 0;
        alpha.pixels[i + 2] = 0;
    }
    BlurCanvas(alpha, blurRadius, rule);
    shadow.pixels.assign(content.pixels.size(), 0);
    shadow.width = content.width;
    shadow.height = content.height;
    shadow.originX = content.originX;
    shadow.originY = content.originY;
    const float tintAlpha = Saturate(color[3]);
    for (unsigned y = 0; y < shadow.height; ++y) {
        for (unsigned x = 0; x < shadow.width; ++x) {
            // 偏移落在采样坐标上，因此小数偏移会被双线性插值，而不是取整。
            // The offset lands on the sampling coordinate, so a fractional offset is interpolated instead of
            // rounded.
            const Rgba blurred = FetchBilinear(alpha, float(x) + 0.5f - offsetX, float(y) + 0.5f - offsetY);
            const float alphaAt = blurred.a * tintAlpha;
            auto* pixel = shadow.pixels.data() + (static_cast<std::size_t>(y) * shadow.width + x) * 4;
            pixel[0] = Quantize(Saturate(color[2]) * alphaAt);
            pixel[1] = Quantize(Saturate(color[1]) * alphaAt);
            pixel[2] = Quantize(Saturate(color[0]) * alphaAt);
            pixel[3] = Quantize(alphaAt);
        }
    }
}

// 把内容画在投影之上：投影在下，内容在上，两者都在层的暂存区域内。
// Lay the content over the shadow: the shadow below and the content above, both inside the layer's scratch
// region.
void MergeShadow(HeadlessTarget::Canvas& canvas, const HeadlessTarget::Canvas& shadow) {
    for (std::size_t i = 0; i + 3 < canvas.pixels.size(); i += 4) {
        const float inverse = 1.0f - float(canvas.pixels[i + 3]) / 255.0f;
        for (int channel = 0; channel < 4; ++channel)
            canvas.pixels[i + channel] = Quantize(float(canvas.pixels[i + channel]) / 255.0f +
                                                 float(shadow.pixels[i + channel]) / 255.0f * inverse);
    }
}

// 噪点：按设备像素坐标与种子做确定性哈希，生成单色胶片颗粒，与 cmm_gpu_draw.cpp 滤镜着色器的模式 3 一致。
// 哈希锚定在设备坐标而非层本地坐标，因此同一像素无论图层摆在哪结果都相同。
// Noise: deterministic per-pixel hash of the device pixel coordinate and the seed produces monochrome film
// grain, matching mode 3 of the filter shader in cmm_gpu_draw.cpp. The hash anchors to the device coordinate
// rather than the layer-local coordinate, so the same pixel yields the same value wherever the layer sits.
void ApplyNoise(HeadlessTarget::Canvas& canvas, float amount, std::uint32_t seed) {
    const float strength = Saturate(amount);
    if (strength <= 0.0f || !canvas.width || !canvas.height || canvas.pixels.empty()) return;
    const float seedF = float(seed);
    for (unsigned y = 0; y < canvas.height; ++y) {
        for (unsigned x = 0; x < canvas.width; ++x) {
            auto* pixel = canvas.pixels.data() + (static_cast<std::size_t>(y) * canvas.width + x) * 4;
            const float a = float(pixel[3]) / 255.0f;
            if (a <= 0.0f) continue;
            // 设备像素中心坐标：画布原点加局部下标再加半像素，与 SV_POSITION 一致。
            // Device pixel centre: canvas origin plus the local index plus a half pixel, matching SV_POSITION.
            const float px = canvas.originX + float(x) + 0.5f;
            const float py = canvas.originY + float(y) + 0.5f;
            // 与 HLSL 完全相同的哈希：frac(sin(dot(pixel, float2(12.9898, 78.233)) + seed * 0.001) * 43758.5453)。
            // The exact same hash as the HLSL: frac(sin(dot(pixel, float2(12.9898, 78.233)) + seed * 0.001) *
            // 43758.5453).
            const float dot = px * 12.9898f + py * 78.233f;
            const float s = std::sin(dot + seedF * 0.001f) * 43758.5453f;
            const float n = s - std::floor(s);
            const float grain = (n - 0.5f) * 2.0f * strength;
            // 先反预乘，叠加颗粒并饱和，再重新预乘；alpha 不变。
            // Un-premultiply, add the grain and saturate, then premultiply again; alpha is unchanged.
            const float invA = 1.0f / (std::max)(a, 0.00001f);
            const float b = Saturate(float(pixel[0]) / 255.0f * invA + grain) * a;
            const float g = Saturate(float(pixel[1]) / 255.0f * invA + grain) * a;
            const float r = Saturate(float(pixel[2]) / 255.0f * invA + grain) * a;
            pixel[0] = Quantize(b);
            pixel[1] = Quantize(g);
            pixel[2] = Quantize(r);
        }
    }
}

// 颜色矩阵：与 cmm_gpu_draw.cpp 滤镜着色器的模式 2 逐像素一致。先反预乘到 0..1 直通 alpha 空间，
// 用 5x4 行主序矩阵变换（前四行是 R/G/B/A 输出对 (R,G,B,A) 输入的系数，最后一行下标 16 到 19 是加性偏移），
// 再按混合比在直通色与变换色之间插值，饱和后重新预乘。全透明像素也参与变换——与 HLSL 相同，
// 加性偏移可以让透明像素显色，因此这里不能像噪点那样跳过 alpha 为零的像素。
// Colour matrix: per-pixel identical to mode 2 of the filter shader in cmm_gpu_draw.cpp. Un-premultiplies into
// 0..1 straight-alpha space, applies the 5x4 row-major matrix (the first four rows hold the R/G/B/A output
// coefficients over (R,G,B,A) inputs, the last row at indices 16 to 19 is the additive offset), lerps between
// the straight and the transformed colour by the blend, saturates and premultiplies again. Fully transparent
// pixels take part too — exactly like the HLSL, the additive offset can give a transparent pixel colour, so
// unlike the noise pass this must not skip zero-alpha pixels.
void ApplyColorMatrix(HeadlessTarget::Canvas& canvas, const float matrix[20], float amount) {
    const float blend = Saturate(amount);
    if (!canvas.width || !canvas.height || canvas.pixels.empty()) return;
    for (std::size_t i = 0; i + 3 < canvas.pixels.size(); i += 4) {
        auto* pixel = canvas.pixels.data() + i;
        const float a = float(pixel[3]) / 255.0f;
        // 与 HLSL 的 float4(texel.rgb / max(texel.a, 0.00001), texel.a) 逐字一致。
        // Verbatim the HLSL's float4(texel.rgb / max(texel.a, 0.00001), texel.a).
        const float invA = 1.0f / (std::max)(a, 0.00001f);
        const float in[4] = {float(pixel[2]) / 255.0f * invA, float(pixel[1]) / 255.0f * invA,
                             float(pixel[0]) / 255.0f * invA, a};
        // out[c] = sum_j(matrix[c*4+j] * in[j]) + matrix[16+c]，通道顺序为 (R,G,B,A)。
        // out[c] = sum_j(matrix[c*4+j] * in[j]) + matrix[16+c], channel order (R,G,B,A).
        float out[4];
        for (int c = 0; c < 4; ++c) {
            float graded = matrix[16 + c];
            for (int j = 0; j < 4; ++j)
                graded += matrix[c * 4 + j] * in[j];
            // lerp(straight, graded, saturate(params.w))，与 HLSL 相同。
            // lerp(straight, graded, saturate(params.w)), same as the HLSL.
            out[c] = Lerp(in[c], graded, blend);
        }
        const float outA = Saturate(out[3]);
        pixel[0] = Quantize(Saturate(out[2]) * outA);
        pixel[1] = Quantize(Saturate(out[1]) * outA);
        pixel[2] = Quantize(Saturate(out[0]) * outA);
        pixel[3] = Quantize(outA);
    }
}

// 着色：与两个 GPU 后端同款折法——把颜色折进同一份 5x4 颜色矩阵的对角线（下标 0/5/10/15），
// 分量按 0..255 除以 255 归一化成 0..1 乘子（与提交 7c52d36 的 GPU 侧修复同口径），
// 混合强度由 amount 控制。
// Tint: the same fold as both GPU backends — the colour goes onto the diagonal (indices 0/5/10/15) of the same
// 5x4 colour matrix, the 0..255 components are normalized by 255 into 0..1 multipliers (the same rule as the
// GPU-side fix in commit 7c52d36), and the blend strength comes from amount.
void ApplyTint(HeadlessTarget::Canvas& canvas, const float color[4], float amount) {
    float matrix[20]{};
    matrix[0] = color[0] / 255.f;
    matrix[5] = color[1] / 255.f;
    matrix[10] = color[2] / 255.f;
    matrix[15] = color[3] / 255.f;
    ApplyColorMatrix(canvas, matrix, amount);
}

// 把一层合成回父画布：区域内逐像素取 src = canvas * 层不透明度，再按预乘 source-over 叠加。
// 区域是设备坐标，已与裁剪和设备边界求交；这里再相交一次，保证绝不出界。
// Composite one layer back onto its parent canvas: inside the region every pixel becomes src = canvas * layer
// opacity and lands through a premultiplied source-over. The region is in device coordinates and already
// intersected with the clip and the device, and the intersection is applied once more here so nothing escapes.
void CompositeLayer(const SurfaceView& destination, const HeadlessTarget::Canvas& source, float left, float top,
                    float right, float bottom, float opacity) {
    const float alpha = Saturate(opacity);
    if (!(alpha > 0.0f) || !source.width || !source.height || !destination.pixels) return;
    const long firstX = (std::max)(static_cast<long>(std::floor(left)), 0L);
    const long lastX = (std::min)(static_cast<long>(std::ceil(right)), static_cast<long>(destination.width));
    const long firstY = (std::max)(static_cast<long>(std::floor(top)), 0L);
    const long lastY = (std::min)(static_cast<long>(std::ceil(bottom)), static_cast<long>(destination.height));
    for (long y = firstY; y < lastY; ++y) {
        const long sourceY = y - static_cast<long>(source.originY);
        if (sourceY < 0 || sourceY >= static_cast<long>(source.height)) continue;
        for (long x = firstX; x < lastX; ++x) {
            const long sourceX = x - static_cast<long>(source.originX);
            if (sourceX < 0 || sourceX >= static_cast<long>(source.width)) continue;
            const auto* sourcePixel =
                source.pixels.data() + (static_cast<std::size_t>(sourceY) * source.width + sourceX) * 4;
            auto* pixel = destination.pixels +
                          (static_cast<std::size_t>(y - static_cast<long>(destination.originY)) *
                               destination.width +
                           static_cast<std::size_t>(x - static_cast<long>(destination.originX))) *
                              4;
            const float sourceAlpha = float(sourcePixel[3]) / 255.0f * alpha;
            const float inverse = 1.0f - sourceAlpha;
            pixel[0] = Quantize(float(sourcePixel[0]) / 255.0f * alpha + float(pixel[0]) / 255.0f * inverse);
            pixel[1] = Quantize(float(sourcePixel[1]) / 255.0f * alpha + float(pixel[1]) / 255.0f * inverse);
            pixel[2] = Quantize(float(sourcePixel[2]) / 255.0f * alpha + float(pixel[2]) / 255.0f * inverse);
            pixel[3] = Quantize(sourceAlpha + float(pixel[3]) / 255.0f * inverse);
        }
    }
}

} // namespace

void HeadlessTarget::ResetCanvas(Canvas& canvas, unsigned width, unsigned height, float originX, float originY) {
    canvas.pixels.assign(static_cast<std::size_t>(width) * height * 4, 0);
    canvas.width = width;
    canvas.height = height;
    canvas.originX = originX;
    canvas.originY = originY;
}

void HeadlessTarget::Resize(unsigned width, unsigned height) {
    width_ = width;
    height_ = height;
    skippedInstances_ = 0;
    rejectedLayers_ = 0;
    skippedRegions_ = 0;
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
    return Draw(batch, {}, nullptr, sdrWhiteNits);
}

bool HeadlessTarget::Draw(const rendering::GpuDrawBatch& batch, const std::vector<LayerSpec>& layers,
                          const HeadlessTarget* gameFrame, float sdrWhiteNits) {
    if (!width_ || !height_ || pixels_.empty()) return false;
    FrameSources sources;
    const auto& clipDescriptors = batch.ClipDescriptors();
    const auto& clipPathVertices = batch.ClipPathVertices();
    sources.atlas = FromTexture(batch.Atlas(), kAtlasWidth, kAtlasHeight);
    sources.uiAtlas = FromTexture(batch.UiAtlas(), kUiAtlasWidth, kUiAtlasHeight);
    sources.uiAtlasSlices = &batch.UiAtlas();
    sources.uiAtlasSliceCount = batch.UiAtlasSlices();
    sources.white = sdrWhiteNits;

    // 合成游戏画面：只在调用方确实提供时可用，声明 includeGameFrame 的层读它。
    // The synthetic game frame is available only when the caller supplies it; a layer declaring includeGameFrame
    // reads it.
    Canvas background;
    if (gameFrame && gameFrame->Width() && gameFrame->Height()) {
        background.pixels = gameFrame->Pixels();
        background.width = gameFrame->Width();
        background.height = gameFrame->Height();
        sources.background = &background;
    }

    const auto& instances = batch.Instances();
    const auto viewOf = [](const Canvas& canvas) {
        return SurfaceView{const_cast<std::uint8_t*>(canvas.pixels.data()), canvas.width, canvas.height,
                           canvas.originX, canvas.originY};
    };
    const SurfaceView target{pixels_.data(), width_, height_, 0.0f, 0.0f};
    unsigned cursor = 0;
    float layerArea = 0.0f;
    const float budget = float(width_) * float(height_);

    for (const auto& layer : layers) {
        // 层区间之前的内容直接画进目标。
        // Content before the layer's range draws straight into the target.
        if (layer.first > cursor) {
            DrawInstances(target, instances, clipDescriptors, clipPathVertices, cursor,
                          layer.first - cursor, sources, skippedInstances_);
            cursor = layer.first;
        }
        // 有效区域 = 范围 ∩ 裁剪 ∩ 设备，再按 3 sigma 与投影偏移的绝对值膨胀。
        // Effective region = bounds intersected with the clip and the device bounds, then inflated by 3 sigma
        // plus the absolute shadow offset.
        float left = layer.bounds.left;
        float top = layer.bounds.top;
        float right = layer.bounds.right;
        float bottom = layer.bounds.bottom;
        const bool clipped = layer.clip.right > layer.clip.left && layer.clip.bottom > layer.clip.top;
        if (clipped) {
            left = (std::max)(left, layer.clip.left);
            top = (std::max)(top, layer.clip.top);
            right = (std::min)(right, layer.clip.right);
            bottom = (std::min)(bottom, layer.clip.bottom);
        }
        float sigma = 0.0f;
        float shadowSpan = 0.0f;
        const unsigned filterCount = (std::min)(layer.filterCount, kMaxLayerFilters);
        for (unsigned i = 0; i < filterCount; ++i) {
            const auto& filter = layer.filters[i];
            // 只有模糊与投影贡献 sigma；噪点、颜色矩阵与着色都不模糊，半径字段对它们没有意义。
            // Only blur and shadow contribute sigma; noise, colour matrix and tint do not blur and their radius
            // field is meaningless.
            if (filter.kind == LayerFilter::Kind::Blur || filter.kind == LayerFilter::Kind::Shadow)
                sigma = (std::max)(sigma, filter.radius * 0.5f);
            if (filter.kind == LayerFilter::Kind::Shadow) {
                shadowSpan = (std::max)(shadowSpan, (std::max)(std::fabs(filter.offset[0]),
                                                               std::fabs(filter.offset[1])));
            }
        }
        // 合成范围是膨胀前的有效区域：模糊要拿到区域外的样本，但合成绝不能越过裁剪，
        // 否则被裁剪的行会出现糊到行外的光晕。窗口因此分成两份：临时区域按半径膨胀，合成只用内容框。
        // The composite box is the effective region before inflation: the blur needs samples from outside the
        // box, but the composite must never cross the clip, or a clipped row would bleed a halo outside itself.
        // The window is therefore kept twice: the scratch region is inflated by the radius and the composite
        // only covers the content box.
        const float contentLeft = left;
        const float contentTop = top;
        const float contentRight = right;
        const float contentBottom = bottom;
        // 投影必然落在内容框之外：合成框按每个投影滤镜的偏移与 3 sigma 扩张，再与裁剪求交。
        // 纯模糊层的合成框保持内容框，因此被裁剪的行仍不会糊到行外。
        // A shadow necessarily falls outside the content box, so the composite box grows by each shadow filter's
        // offset plus 3 sigma and then meets the clip. A blur-only layer keeps the content box, so a clipped row
        // still cannot smear outside itself.
        float compositeLeft = contentLeft;
        float compositeTop = contentTop;
        float compositeRight = contentRight;
        float compositeBottom = contentBottom;
        for (unsigned i = 0; i < filterCount; ++i) {
            const auto& filter = layer.filters[i];
            if (filter.kind != LayerFilter::Kind::Shadow) continue;
            const float extent = filter.radius * 1.5f + 1.0f;
            compositeLeft = (std::min)(compositeLeft, contentLeft - extent - (std::max)(0.0f, -filter.offset[0]));
            compositeTop = (std::min)(compositeTop, contentTop - extent - (std::max)(0.0f, -filter.offset[1]));
            compositeRight = (std::max)(compositeRight, contentRight + extent + (std::max)(0.0f, filter.offset[0]));
            compositeBottom =
                (std::max)(compositeBottom, contentBottom + extent + (std::max)(0.0f, filter.offset[1]));
        }
        if (clipped) {
            compositeLeft = (std::max)(compositeLeft, layer.clip.left);
            compositeTop = (std::max)(compositeTop, layer.clip.top);
            compositeRight = (std::min)(compositeRight, layer.clip.right);
            compositeBottom = (std::min)(compositeBottom, layer.clip.bottom);
        }
        const float pad = 3.0f * sigma + shadowSpan + 1.0f;
        left = std::clamp(left - pad, 0.0f, float(width_));
        top = std::clamp(top - pad, 0.0f, float(height_));
        right = std::clamp(right + pad, 0.0f, float(width_));
        bottom = std::clamp(bottom + pad, 0.0f, float(height_));
        if (right <= left || bottom <= top || contentRight <= contentLeft || contentBottom <= contentTop) {
            cursor = layer.first + layer.count;
            continue;
        }
        // 拒绝：声明了游戏画面却没有可用画面，或本帧层面积超过一屏等效。
        // 被拒绝的层不做滤镜，按回退画法直接画在目标上。
        // Rejection: the game frame was declared without a usable copy, or the frame's layer area exceeds one
        // full-screen equivalent. A rejected layer draws unfiltered straight onto the target.
        const float area = (contentRight - contentLeft) * (contentBottom - contentTop);
        const bool rejectedReason = (layer.includeGameFrame && !sources.background) ||
                                    layerArea + area > budget;
        if (rejectedReason) {
            ++rejectedLayers_;
            DrawInstances(target, instances, clipDescriptors, clipPathVertices, layer.first,
                          layer.count, sources, skippedInstances_);
            cursor = layer.first + layer.count;
            continue;
        }
        layerArea += area;

        // 暂存区域只覆盖有效区域，因此原点带进画布。
        // The scratch region covers only the effective area, so its origin is carried in the canvas.
        Canvas scratch;
        ResetCanvas(scratch, static_cast<unsigned>(right - left), static_cast<unsigned>(bottom - top), left, top);
        // 声明了游戏画面的层以合成游戏画面为底，并按夹取规则取样：画面之外没有内容。
        // A layer that declares the game frame starts from the synthetic frame, sampled with clamping because
        // there is nothing beyond the frame.
        if (layer.includeGameFrame && sources.background) {
            const SampleSurface frame{sources.background->pixels.data(), sources.background->width,
                                      sources.background->height};
            for (unsigned y = 0; y < scratch.height; ++y) {
                for (unsigned x = 0; x < scratch.width; ++x) {
                    const float u = (scratch.originX + float(x) + 0.5f) /
                                    float((std::max)(frame.width, 1u));
                    const float v = (scratch.originY + float(y) + 0.5f) /
                                    float((std::max)(frame.height, 1u));
                    const Rgba texel = SampleLinear(frame, u, v, EdgeRule::Clamp);
                    auto* pixel = scratch.pixels.data() +
                                  (static_cast<std::size_t>(y) * scratch.width + x) * 4;
                    pixel[0] = Quantize(texel.b);
                    pixel[1] = Quantize(texel.g);
                    pixel[2] = Quantize(texel.r);
                    pixel[3] = Quantize(texel.a);
                }
            }
        }
        DrawInstances(viewOf(scratch), instances, clipDescriptors, clipPathVertices, layer.first,
                      layer.count, sources, skippedInstances_);

        // 滤镜链按声明次序执行；边缘规则跟随层的来源：自有内容镜像，游戏画面源夹取。
        // The filter chain runs in declared order and the edge rule follows the layer's source: mirrored for its
        // own content and clamped for the game frame.
        const EdgeRule rule = layer.includeGameFrame ? EdgeRule::Clamp : EdgeRule::Mirror;
        for (unsigned i = 0; i < filterCount; ++i) {
            const auto& filter = layer.filters[i];
            if (filter.kind == LayerFilter::Kind::Blur) {
                BlurCanvas(scratch, filter.radius, rule);
            } else if (filter.kind == LayerFilter::Kind::Shadow) {
                Canvas shadow;
                BuildShadow(scratch, shadow, filter.radius, filter.offset[0], filter.offset[1], filter.color,
                            rule);
                MergeShadow(scratch, shadow);
            } else if (filter.kind == LayerFilter::Kind::ColorMatrix) {
                ApplyColorMatrix(scratch, filter.matrix, filter.matrix_amount);
            } else if (filter.kind == LayerFilter::Kind::Tint) {
                ApplyTint(scratch, filter.color, filter.amount);
            } else if (filter.kind == LayerFilter::Kind::Noise) {
                ApplyNoise(scratch, filter.amount, filter.seed);
            }
        }
        CompositeLayer(target, scratch, compositeLeft, compositeTop, compositeRight, compositeBottom,
                       layer.opacity);
        cursor = layer.first + layer.count;
    }
    // 层描述之后的剩余实例照常画进目标。
    // Whatever follows the described layers draws into the target as usual.
    if (cursor < instances.size())
        DrawInstances(target, instances, clipDescriptors, clipPathVertices, cursor,
                      static_cast<unsigned>(instances.size()) - cursor, sources, skippedInstances_);
    return true;
}

bool HeadlessTarget::DrawWithSurfaces(const rendering::GpuDrawBatch& batch, float sdrWhiteNits) {
    if (!width_ || !height_ || pixels_.empty()) return false;
    const auto& operations = batch.LayerOperations();
    const auto& clipDescriptors = batch.ClipDescriptors();
    const auto& clipPathVertices = batch.ClipPathVertices();

    FrameSources sources;
    sources.atlas = FromTexture(batch.Atlas(), kAtlasWidth, kAtlasHeight);
    sources.uiAtlas = FromTexture(batch.UiAtlas(), kUiAtlasWidth, kUiAtlasHeight);
    sources.uiAtlasSlices = &batch.UiAtlas();
    sources.uiAtlasSliceCount = batch.UiAtlasSlices();
    sources.white = sdrWhiteNits;

    // 实例副本：SURFACE_REGION 占位实例的采样 UV 在这里按表面实际尺寸折算，与两个 GPU 后端 Record
    // 期的修补同款同数学（共用 FixupSurfaceRegionInstance）。
    // A copy of the instances: the SURFACE_REGION placeholder UVs are computed here from the surface's real
    // size, the same record-time fixup with the same math as both GPU backends (they share
    // FixupSurfaceRegionInstance).
    std::vector<GpuDrawBatch::Instance> instances = batch.Instances();
    // 只读的 "@background" 采样游戏帧副本；无头环境没有真实游戏画面，用一张与目标同尺寸的纯色画布占位
    // （Present 后端的副本即交换链尺寸，也就是目标尺寸）。占位色取不透明中灰，预乘 BGRA 下即 (64,64,64,255)。
    // The read-only "@background" samples the game-frame copy; headless has no real game frame, so a solid
    // color canvas the size of the target stands in (the Present backend's copy is the swap-chain size, which
    // is the target size). The placeholder color is opaque mid gray, (64,64,64,255) in premultiplied BGRA.
    Canvas backgroundPlaceholder;
    ResetCanvas(backgroundPlaceholder, width_, height_, 0.0f, 0.0f);
    for (std::size_t i = 0; i + 3 < backgroundPlaceholder.pixels.size(); i += 4) {
        backgroundPlaceholder.pixels[i] = 64;
        backgroundPlaceholder.pixels[i + 1] = 64;
        backgroundPlaceholder.pixels[i + 2] = 64;
        backgroundPlaceholder.pixels[i + 3] = 255;
    }
    std::vector<bool> regionSkipped(operations.size(), false);
    for (unsigned index = 0; index < operations.size(); ++index) {
        const auto& operation = operations[index];
        if (operation.kind != CRIMSON_DRAW_OFFSCREEN_BEGIN && operation.kind != CRIMSON_DRAW_SURFACE_REGION)
            continue;
        if (operation.surfaceName == rendering::kSurfaceBackground) {
            // "@background" 不是可创建的渲染目标：OFFSCREEN_BEGIN 对它在录制期已被拒绝，这里只处理采样，
            // 采样 UV 按占位画布（即副本）尺寸折算，与 GPU 后端按副本尺寸折算同口径。
            // "@background" is not a creatable render target: an OFFSCREEN_BEGIN on it was refused at record
            // time, so only sampling is handled here, with the sampling UVs computed from the placeholder
            // (that is, the copy) size — the same rule as the GPU backends computing them from the copy size.
            if (operation.kind != CRIMSON_DRAW_SURFACE_REGION) continue;
            if (operation.instanceIndex >= instances.size() ||
                !rendering::FixupSurfaceRegionInstance(instances[operation.instanceIndex], operation.surfaceSource,
                                                       width_, height_)) {
                regionSkipped[index] = true;
            }
            continue;
        }
        // 表面按当前目标尺寸确保存在；尺寸变化重建，内容随之失效，与 GPU 后端同口径。
        // Ensure the surface at the current target size; a size change rebuilds it and invalidates the content,
        // the same rule as the GPU backends.
        auto& surface = surfaces_[operation.surfaceName];
        if (surface.width != width_ || surface.height != height_)
            ResetCanvas(surface, width_, height_, 0.0f, 0.0f);
        if (operation.kind != CRIMSON_DRAW_SURFACE_REGION) continue;
        if (operation.instanceIndex >= instances.size() ||
            !rendering::FixupSurfaceRegionInstance(instances[operation.instanceIndex], operation.surfaceSource,
                                                   width_, height_)) {
            regionSkipped[index] = true;
        }
    }

    const auto viewOf = [](const Canvas& canvas) {
        return SurfaceView{const_cast<std::uint8_t*>(canvas.pixels.data()), canvas.width, canvas.height,
                           canvas.originX, canvas.originY};
    };
    const SurfaceView target{pixels_.data(), width_, height_, 0.0f, 0.0f};

    // 与两个 GPU 后端 renderSegment 同构的递归分段：activeSurface 是当前作为渲染目标的命名表面名称，
    // 采样它构成反馈环，据此跳过。
    // A recursive segmentation isomorphic to both GPU backends' renderSegment: activeSurface names the named
    // surface currently serving as the render target; sampling it would be a feedback loop and is skipped on
    // that basis.
    std::function<bool(unsigned, unsigned, unsigned, unsigned, const SurfaceView&, const std::string&)>
        renderSegment;
    renderSegment = [&](unsigned opFirst, unsigned opLast, unsigned instanceFirst, unsigned instanceLast,
                        const SurfaceView& destination, const std::string& activeSurface) {
        unsigned cursor = instanceFirst;
        unsigned op = opFirst;
        while (op < opLast) {
            const auto& operation = operations[op];
            if (operation.kind == CRIMSON_DRAW_SURFACE_REGION) {
                if (cursor < operation.instanceIndex)
                    DrawInstances(destination, instances, clipDescriptors, clipPathVertices, cursor,
                                  operation.instanceIndex - cursor, sources, skippedInstances_);
                if (operation.surfaceName == rendering::kSurfaceBackground) {
                    // 与 GPU 后端同口径：只读的 "@background" 采样游戏帧副本，无头环境读纯色占位画布；
                    // 它永远不会是当前渲染目标，不存在反馈环。
                    // The same rule as the GPU backends: the read-only "@background" samples the game-frame
                    // copy, which headless reads from the solid-color placeholder; it is never the current
                    // render target, so no feedback loop is possible.
                    if (!regionSkipped[op] && operation.instanceIndex < instances.size()) {
                        FrameSources regionSources = sources;
                        regionSources.uiAtlas = SampleSurface{backgroundPlaceholder.pixels.data(),
                                                              backgroundPlaceholder.width,
                                                              backgroundPlaceholder.height};
                        DrawInstances(destination, instances, clipDescriptors, clipPathVertices,
                                      operation.instanceIndex, 1, regionSources, skippedInstances_);
                    } else {
                        ++skippedRegions_;
                    }
                    cursor = operation.instanceIndex + 1;
                    ++op;
                    continue;
                }
                const auto found = surfaces_.find(operation.surfaceName);
                if (!regionSkipped[op] && found != surfaces_.end() &&
                    operation.surfaceName != activeSurface && operation.instanceIndex < instances.size()) {
                    // kind 6 的采样槽换成命名表面，其余资源照旧；线性过滤与夹取寻址与 GPU 的 s0 一致。
                    // The kind 6 sample slot becomes the named surface and every other resource stays; the
                    // linear filter and clamp addressing match the GPU's s0.
                    FrameSources regionSources = sources;
                    regionSources.uiAtlas = SampleSurface{found->second.pixels.data(), found->second.width,
                                                          found->second.height};
                    DrawInstances(destination, instances, clipDescriptors, clipPathVertices,
                                  operation.instanceIndex, 1, regionSources, skippedInstances_);
                } else {
                    ++skippedRegions_;
                }
                cursor = operation.instanceIndex + 1;
                ++op;
                continue;
            }
            if (operation.kind == CRIMSON_DRAW_OFFSCREEN_BEGIN) {
                if (operation.endOperationIndex >= opLast || operation.endOperationIndex <= op) return false;
                if (cursor < operation.instanceIndex)
                    DrawInstances(destination, instances, clipDescriptors, clipPathVertices, cursor,
                                  operation.instanceIndex - cursor, sources, skippedInstances_);
                const auto found = surfaces_.find(operation.surfaceName);
                if (found == surfaces_.end()) {
                    // 取不到表面按 GPU 后端同口径退化：内容直接画进父目标；前缀已经画过，从作用域起点接着画。
                    // The same degrade rule as the GPU backends: without a surface the content draws straight
                    // into the parent target; the prefix was drawn, so drawing resumes at the scope start.
                    ++rejectedLayers_;
                    if (operation.instanceIndex < operation.endInstanceIndex)
                        DrawInstances(destination, instances, clipDescriptors, clipPathVertices,
                                      operation.instanceIndex,
                                      operation.endInstanceIndex - operation.instanceIndex, sources,
                                      skippedInstances_);
                    cursor = operation.endInstanceIndex;
                    op = operation.endOperationIndex + 1;
                    continue;
                }
                auto& surface = found->second;
                if (operation.clearSurface) {
                    // 清屏色按预乘 BGRA 逐字节写入，与 GPU 后端 ClearRenderTargetView 写入的同值。
                    // The clear color is written byte for byte as premultiplied BGRA, the same values the GPU
                    // backends' ClearRenderTargetView writes.
                    for (std::size_t i = 0; i + 3 < surface.pixels.size(); i += 4) {
                        surface.pixels[i] = operation.clearColor.b;
                        surface.pixels[i + 1] = operation.clearColor.g;
                        surface.pixels[i + 2] = operation.clearColor.r;
                        surface.pixels[i + 3] = operation.clearColor.a;
                    }
                }
                if (!renderSegment(op + 1, operation.endOperationIndex, operation.instanceIndex,
                                   operation.endInstanceIndex, viewOf(surface), operation.surfaceName))
                    return false;
                cursor = operation.endInstanceIndex;
                op = operation.endOperationIndex + 1;
                continue;
            }
            if (operation.kind == CRIMSON_DRAW_LAYER_BEGIN) {
                if (operation.endOperationIndex >= opLast || operation.endOperationIndex <= op) return false;
                // 图层不在这里解释：内容按退化口径原样画进当前目标并计数，混用批次请用 LayerSpec 重载。
                // Layers are not interpreted here: the content draws into the current target under the degrade
                // rule and is counted; use the LayerSpec overload for a mixed batch.
                ++rejectedLayers_;
                if (cursor < operation.endInstanceIndex)
                    DrawInstances(destination, instances, clipDescriptors, clipPathVertices, cursor,
                                  operation.endInstanceIndex - cursor, sources, skippedInstances_);
                cursor = operation.endInstanceIndex;
                op = operation.endOperationIndex + 1;
                continue;
            }
            // 直接走到某个 END 操作说明嵌套不良构，与 GPU 后端同口径失败。
            // Reaching an END operation directly means malformed nesting and fails, same rule as the GPU
            // backends.
            return false;
        }
        if (cursor < instanceLast)
            DrawInstances(destination, instances, clipDescriptors, clipPathVertices, cursor,
                          instanceLast - cursor, sources, skippedInstances_);
        return true;
    };
    return renderSegment(0, static_cast<unsigned>(operations.size()), 0,
                         static_cast<unsigned>(instances.size()), target, std::string());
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
                    channel = alpha
                        ? static_cast<std::uint8_t>((std::min)(255u, (channel * 255u + alpha / 2u) / alpha))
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
    header[8] = 8;   // 位深
    // Bit depth
    header[9] = 6;   // 颜色类型：RGBA
    // Colour type: RGBA
    header[10] = 0;  // 压缩方法：deflate
    // Compression method: deflate
    header[11] = 0;  // 滤波方法：自适应
    // Filter method: adaptive
    header[12] = 0;  // 交错：无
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
