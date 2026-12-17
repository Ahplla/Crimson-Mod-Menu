#include "cmm_gpu_draw.h"

#include <d3dcompiler.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <cmath>
#include <cstring>
#include <iterator>
#include <string>
#include <utility>

namespace cmm::rendering {
namespace {

using Microsoft::WRL::ComPtr;
constexpr unsigned kAtlasPitch = GpuDrawBatch::AtlasWidth * 4;
// 常驻界面图集的行距；界面图集尺寸独立于字形图集。
// Row pitch of the resident UI atlas, whose size is independent of the glyph atlas.
constexpr unsigned kUiAtlasPitch = GpuDrawBatch::UiAtlasWidth * 4;

std::uint64_t NextGlyphRevision() {
    static std::atomic<std::uint64_t> revision{0};
    return 1 + revision.fetch_add(1, std::memory_order_relaxed);
}

bool Valid(const CrimsonDrawCommand& command) {
    // 路径类型的几何在尾字段里，包围框只描述范围并允许退化，因此与直线一样不受宽高递增约束。
    // Path kinds carry their geometry in the trailing fields and their box may collapse, so like a line they are
    // exempt from the increasing-width-and-height rule.
    const bool strokePath = command.kind == CRIMSON_DRAW_PATH_STROKE;
    const bool fillPath = command.kind == CRIMSON_DRAW_PATH_FILL;
    // 裁剪状态只借用包围框描述裁剪区域，也可以退化为空框表示把内容全部裁掉。
    // The clip state only borrows the box as its region and may collapse to an empty box, which hides everything.
    const bool clipState = command.kind == CRIMSON_DRAW_STATE_CLIP;
    const bool popState = command.kind == CRIMSON_DRAW_STATE_POP;
    if (!((command.kind >= CRIMSON_DRAW_TEXT_UTF8 && command.kind <= CRIMSON_DRAW_PATH_STROKE) || clipState ||
          popState) ||
        !std::isfinite(command.left) || !std::isfinite(command.top) ||
        !std::isfinite(command.right) || !std::isfinite(command.bottom) ||
        !std::isfinite(command.stroke_width) || command.stroke_width < 0 ||
        !std::isfinite(command.radius) || command.radius < 0) return false;
    if (clipState || popState) return true;
    if (fillPath || strokePath) {
        // 空指针、零点数与超过上限的点数一律拒绝，避免按不可信长度读取。
        // Reject a null list, a zero count and any count above the cap so nothing reads an untrusted length.
        if (!command.path_points || !command.path_point_count ||
            command.path_point_count > CRIMSON_DRAW_MAX_PATH_POINTS) return false;
        if (command.path_point_count < (strokePath ? 2u : 3u)) return false;
        for (std::uint32_t i = 0; i < command.path_point_count; ++i) {
            if (!std::isfinite(command.path_points[i].x) || !std::isfinite(command.path_points[i].y))
                return false;
        }
        return true;
    }
    return command.kind == CRIMSON_DRAW_LINE || (command.left < command.right && command.top < command.bottom);
}

// ---- 多边形三角化 ----
// 耳切法处理凹简单多边形；非简单输入（自相交、退化边）由调用方退化为扇形，绝不丢形状。
// Ear clipping handles concave simple polygons; non-simple input (self-intersecting, degenerate edges) degrades to
// a fan in the caller instead of losing the shape.
constexpr float kCrossEpsilon = 1.0e-6f;

// 简单性判定是 O(n²)：点数很大时跳过它，耳切卡住后同样退化到扇形，
// 于是 MaxPathPoints 的 4096 点也不会拖慢一帧。
// The simplicity test is O(n²): above this size it is skipped and a stalled ear clip still degrades to a fan, so a
// 4096-point path never stalls a frame.
constexpr unsigned kSimpleTestLimit = 512u;
constexpr unsigned kMaxBatchPathPoints = GpuDrawBatch::MaxPathPoints;

float Cross(const Point& a, const Point& b, const Point& c) noexcept {
    return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}

bool SamePoint(const Point& a, const Point& b) noexcept { return a.x == b.x && a.y == b.y; }

float SignedArea(const Point* points, unsigned count) noexcept {
    float twice = 0.0f;
    for (unsigned i = 0, previous = count - 1; i < count; previous = i++)
        twice += points[previous].x * points[i].y - points[i].x * points[previous].y;
    return twice * 0.5f;
}

// 三角形的有向面积为正时，点落在三条边左侧即在内部；符号反过来同样成立。
// With a positive oriented area a point inside sits on the left of all three edges, and mirrored input holds too.
bool PointInTriangle(const Point& point, const Point& a, const Point& b, const Point& c, bool positive) noexcept {
    const float d1 = Cross(a, b, point), d2 = Cross(b, c, point), d3 = Cross(c, a, point);
    return positive ? (d1 >= 0.0f && d2 >= 0.0f && d3 >= 0.0f) : (d1 <= 0.0f && d2 <= 0.0f && d3 <= 0.0f);
}

bool OnSegment(const Point& a, const Point& b, const Point& point) noexcept {
    return (std::min)(a.x, b.x) <= point.x && point.x <= (std::max)(a.x, b.x) &&
           (std::min)(a.y, b.y) <= point.y && point.y <= (std::max)(a.y, b.y);
}

// 线段相交判定，含共线接触：端点落在另一条线段上同样算相交。
// Segment intersection including collinear contact: an endpoint lying on the other segment counts as well.
bool SegmentsIntersect(const Point& a, const Point& b, const Point& c, const Point& d) noexcept {
    const float d1 = Cross(a, b, c), d2 = Cross(a, b, d), d3 = Cross(c, d, a), d4 = Cross(c, d, b);
    if (((d1 > kCrossEpsilon && d2 < -kCrossEpsilon) || (d1 < -kCrossEpsilon && d2 > kCrossEpsilon)) &&
        ((d3 > kCrossEpsilon && d4 < -kCrossEpsilon) || (d3 < -kCrossEpsilon && d4 > kCrossEpsilon))) return true;
    if (std::fabs(d1) <= kCrossEpsilon && OnSegment(a, b, c)) return true;
    if (std::fabs(d2) <= kCrossEpsilon && OnSegment(a, b, d)) return true;
    if (std::fabs(d3) <= kCrossEpsilon && OnSegment(c, d, a)) return true;
    if (std::fabs(d4) <= kCrossEpsilon && OnSegment(c, d, b)) return true;
    return false;
}

// 简单多边形判定：不相邻的边不得相交，且不得有重合顶点造成的退化边。
// Simple-polygon test: non-adjacent edges may not intersect and no degenerate edge may repeat a vertex.
// 点数已由路径上限约束，O(n²) 在最坏 256 点下约为三万次比较。
// The path cap bounds the point count, so the O(n²) test stays near thirty thousand comparisons for 256 points.
bool SimplePolygon(const Point* points, unsigned count) {
    for (unsigned i = 0; i < count; ++i) {
        const Point& a = points[i];
        const Point& b = points[(i + 1) % count];
        if (SamePoint(a, b)) return false;
        for (unsigned j = i + 2; j < count; ++j) {
            if ((j + 1) % count == i) continue;   // 相邻边共享顶点，不算相交
            if (SegmentsIntersect(a, b, points[j], points[(j + 1) % count])) return false;
        }
    }
    return true;
}

// 耳切三角化：返回三角形顶点下标三元组。卡住时返回空表，由调用方退化到扇形。
// Ear-clip triangulation returning index triples. A stalled pass returns an empty list so the caller can fall back
// to a fan.
std::vector<unsigned> EarClip(const Point* points, unsigned count) {
    std::vector<unsigned> triangles;
    if (count < 3) return triangles;
    const float area = SignedArea(points, count);
    if (std::fabs(area) <= kCrossEpsilon) return triangles;
    // 逆时针化：有向面积为负时按逆序读取，避免再复制一份点数组。
    // Normalize to counter-clockwise: a negative area reads the ring backwards instead of copying the points.
    std::vector<unsigned> ring(count);
    for (unsigned i = 0; i < count; ++i) ring[i] = area > 0.0f ? i : count - 1 - i;
    triangles.reserve(std::size_t(count - 2) * 3);
    while (ring.size() >= 3) {
        bool clipped = false;
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const unsigned previous = ring[(i + ring.size() - 1) % ring.size()];
            const unsigned current = ring[i];
            const unsigned next = ring[(i + 1) % ring.size()];
            const Point& a = points[previous];
            const Point& b = points[current];
            const Point& c = points[next];
            if (Cross(a, b, c) <= kCrossEpsilon) continue;   // 反身顶点或共线：不是耳
            bool blocked = false;
            for (const unsigned other : ring) {
                if (other == previous || other == current || other == next) continue;
                if (PointInTriangle(points[other], a, b, c, true)) { blocked = true; break; }
            }
            if (blocked) continue;
            triangles.push_back(previous);
            triangles.push_back(current);
            triangles.push_back(next);
            ring.erase(ring.begin() + static_cast<std::ptrdiff_t>(i));
            clipped = true;
            break;
        }
        if (!clipped) return {};
    }
    return triangles;
}

// 形状以像素距离计算覆盖率。图像和字形共用预乘 BGRA 图集。
// Shapes use pixel-distance coverage. Images and glyphs share a premultiplied BGRA atlas.
constexpr char kShader[] = R"hlsl(
struct Instance {
    float4 bounds;
    float4 color;
    float4 params;
    float4 uvRect;
    float4 clip;
    // 旋转位图的 UV 基底：xy 第一条边向量，zw 第二条边向量，原点为 bounds.xy；全零表示轴对齐。
    // UV basis of a rotated bitmap: xy is the first edge vector and zw the second, with the origin in bounds.xy;
    // all zero means axis-aligned.
    float4 uvBasis;
};
StructuredBuffer<Instance> instances : register(t0);
Texture2D<float4> atlas : register(t1);
Texture2D<float4> uiAtlas : register(t2);
SamplerState sampler0 : register(s0);
cbuffer Frame : register(b0) { float2 size; float white; float pad; };
struct Vertex {
    float4 position : SV_POSITION;
    nointerpolation uint shapeId : INDEX;
};
Vertex VS(uint vertex : SV_VertexID, uint id : SV_InstanceID) {
    Instance item = instances[id];
    float2 uv = float2((vertex == 1 || vertex == 2 || vertex == 4) ? 1 : 0,
                       vertex >= 2 && vertex != 3 ? 1 : 0);
    float2 position = lerp(item.bounds.xy, item.bounds.zw, uv);
    float kind = item.params.x;
    if (kind == 2) {
        float2 start = item.bounds.xy, finish = item.bounds.zw;
        float2 delta = finish - start;
        float length0 = length(delta);
        float2 axis = length0 > 0.0001 ? delta / length0 : float2(1, 0);
        float2 perpendicular = float2(-axis.y, axis.x);
        float pad = item.params.y * 0.5 + 1;
        position = start + axis * lerp(-pad, length0 + pad, uv.x) + perpendicular * lerp(-pad, pad, uv.y);
    } else if (kind == 7) {
        // 三角形：三个顶点直接来自实例（p0=bounding.xy、p1=bounding.zw、p2=params.yz）；
        // 六次顶点调用里的第二个三角形退化成一个点，保证同一像素只被混合一次。
        // Triangle: the three vertices come straight from the instance (p0=bounds.xy, p1=bounds.zw,
        // p2=params.yz); the second triangle of the six vertex calls collapses to one point so no pixel is
        // blended twice.
        position = vertex >= 3 ? item.bounds.xy
            : (vertex == 2 ? item.params.yz : (vertex == 1 ? item.bounds.zw : item.bounds.xy));
    } else if (kind < 2) {
        float pad = 1.0 + item.params.y * 0.5;
        position += lerp(-pad, pad, uv);
    } else if (kind == 6 && (dot(item.uvBasis.xy, item.uvBasis.xy) + dot(item.uvBasis.zw, item.uvBasis.zw)) > 0) {
        // 旋转位图：每个角取原点加两条边向量的组合，各自带自己的 uv，旋转与错切都精确。
        // A rotated bitmap: each corner is the origin plus a combination of the two edge vectors, so every corner
        // carries its own uv and rotation and shear are exact.
        position = item.bounds.xy + uv.x * item.uvBasis.xy + uv.y * item.uvBasis.zw;
    }
    Vertex output;
    output.position = float4(position / size * float2(2, -2) + float2(-1, 1), 0, 1);
    output.shapeId = id;
    return output;
}
float3 LinearSrgb(float3 value) {
    return lerp(pow((value + 0.055) / 1.055, 2.4), value / 12.92, step(value, 0.04045));
}
float4 PS(Vertex input) : SV_TARGET {
    Instance item = instances[input.shapeId];
    float kind = item.params.x;
    float2 p = input.position.xy;
    if (item.clip.z > item.clip.x && (any(p < item.clip.xy) || any(p >= item.clip.zw))) discard;
    float4 color = item.color;
    if (kind == 7) {
        // 三角形：重心坐标内测 —— 三条边的有向距离取最小者即内部深度（负值在外部），
        // 1 像素解析抗锯齿把深度换算成覆盖率，输出保持预乘，裁剪与白点映射与其他类型一致。
        // Triangle: a barycentric inside test. The smallest signed edge distance is the interior depth, negative
        // outside; an analytical one-pixel edge turns it into coverage. Output stays premultiplied, and clip and
        // SDR white mapping behave exactly as for the other kinds.
        float2 a = item.bounds.xy;
        float2 b = item.bounds.zw;
        float2 c = item.params.yz;
        float2 ab = b - a, bc = c - b, ca = a - c;
        float twiceArea = ab.x * bc.y - ab.y * bc.x;
        float coverage = 0;
        // 零面积三角形不覆盖任何像素：分母同时用于判断退化，避免除零。
        // A zero-area triangle covers nothing; the same determinant detects degeneracy and avoids division by zero.
        if (abs(twiceArea) > 0.0001) {
            float orientation = twiceArea > 0 ? 1.0 : -1.0;
            float d0 = (ab.x * (p.y - a.y) - ab.y * (p.x - a.x)) * orientation / max(length(ab), 0.0001);
            float d1 = (bc.x * (p.y - b.y) - bc.y * (p.x - b.x)) * orientation / max(length(bc), 0.0001);
            float d2 = (ca.x * (p.y - c.y) - ca.y * (p.x - c.x)) * orientation / max(length(ca), 0.0001);
            coverage = saturate(0.5 + min(d0, min(d1, d2)));
        }
        color.a *= coverage;
        if (white > 0) color.rgb = LinearSrgb(color.rgb) * (white / 80.0);
        return float4(color.rgb * color.a, color.a);
    }
    if (kind == 6) {
        float2 basisU = item.uvBasis.xy;
        float2 basisV = item.uvBasis.zw;
        float2 t;
        if (dot(basisU, basisU) + dot(basisV, basisV) > 0) {
            // 旋转位图：解出角点坐标 (u,v)，越出 [0,1] 的像素不画，与轴对齐位图的硬边一致。
            // A rotated bitmap solves its corner coordinates (u,v); anything outside [0,1] is dropped, matching the
            // hard edge of an axis-aligned bitmap.
            float2 d = p - item.bounds.xy;
            float determinant = basisU.x * basisV.y - basisU.y * basisV.x;
            if (abs(determinant) < 0.000001) discard;
            t = float2((d.x * basisV.y - d.y * basisV.x) / determinant,
                       (basisU.x * d.y - basisU.y * d.x) / determinant);
            if (any(t < 0) || any(t > 1)) discard;
        } else {
            t = (p - item.bounds.xy) / (item.bounds.zw - item.bounds.xy);
        }
        float4 texel = uiAtlas.Sample(sampler0, lerp(item.uvRect.xy, item.uvRect.zw, t));
        color = float4(texel.rgb / max(texel.a, 0.00001) * item.color.rgb, texel.a * item.color.a);
        if (white > 0) color.rgb = LinearSrgb(color.rgb) * (white / 80.0);
        return float4(color.rgb * color.a, color.a);
    }
    if (kind == 5) {
        float2 span = item.bounds.zw - item.bounds.xy;
        float t = item.params.z > 0.5
            ? saturate((p.y - item.bounds.y) / max(span.y, 0.0001))
            : saturate((p.x - item.bounds.x) / max(span.x, 0.0001));
        const float mode = item.uvBasis.x;
        const float2 uv = (p - item.bounds.xy) / max(span, float2(0.0001, 0.0001));
        const float angle = item.uvBasis.y;
        const float2 direction = float2(cos(angle), sin(angle));
        if (mode == 1) t = 0.5 + dot(uv - 0.5, direction) / (abs(direction.x) + abs(direction.y));
        else if (mode == 2) t = length(uv - 0.5) * 2;
        else if (mode == 3) t = frac((atan2(uv.y - 0.5, uv.x - 0.5) - angle) / 6.283185307);
        if (abs(item.uvBasis.z) > 0) {
            const float scale = abs(item.uvBasis.z);
            t = t * scale + item.uvBasis.w;
            t = item.uvBasis.z < 0 ? 1 - abs(frac(t * 0.5) * 2 - 1) : frac(t);
        } else {
            t = saturate(t + item.uvBasis.w);
        }
        color = lerp(item.color, item.uvRect, t);
    } else if (kind >= 3) {
        float2 t = (p - item.bounds.xy) / (item.bounds.zw - item.bounds.xy);
        float2 uv = lerp(item.uvRect.xy, item.uvRect.zw, t);
        if (kind == 3) {
            const float halfTexel = 0.5 / 2048.0;
            uv = clamp(uv, item.uvRect.xy + halfTexel, item.uvRect.zw - halfTexel);
        }
        float4 texel = atlas.Sample(sampler0, uv);
        if (kind == 4) color.a *= texel.a;
        else color = float4(texel.rgb / max(texel.a, 0.00001), texel.a);
    } else {
        float distance0;
        float stroke = item.params.y;
        if (kind == 2) {
            float2 segment = item.bounds.zw - item.bounds.xy;
            float2 d = p - item.bounds.xy;
            distance0 = length(d - segment * saturate(dot(d, segment) / max(dot(segment, segment), 0.00001)));
        } else {
            float2 halfSize = (item.bounds.zw - item.bounds.xy) * 0.5;
            float2 d = abs(p - (item.bounds.xy + halfSize));
            if (kind == 1) {
                float k = length(d / halfSize);
                distance0 = (k - 1.0) * min(halfSize.x, halfSize.y);
            } else {
                float radius = item.params.z;
                float2 q = d - halfSize + radius;
                distance0 = length(max(q, 0)) + min(max(q.x, q.y), 0) - radius;
            }
        }
        color.a *= saturate(0.5 - (stroke > 0 ? abs(distance0) - stroke * 0.5 : distance0));
    }
    if (white > 0) color.rgb = LinearSrgb(color.rgb) * (white / 80.0);
    return float4(color.rgb * color.a, color.a);
}
)hlsl";

// 同一组字节码供两个后端与所有设备复用。
// Reuse one set of shader bytecode across both backends and all devices.
bool DrawShaders(ComPtr<ID3DBlob>& vertex, ComPtr<ID3DBlob>& pixel) {
    static std::once_flag once;
    static ComPtr<ID3DBlob> cachedVertex, cachedPixel;
    std::call_once(once, [] {
        if (FAILED(D3DCompile(kShader, sizeof(kShader)-1, nullptr, nullptr, nullptr,
                             "VS", "vs_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cachedVertex, nullptr)) ||
            FAILED(D3DCompile(kShader, sizeof(kShader)-1, nullptr, nullptr, nullptr,
                             "PS", "ps_5_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &cachedPixel, nullptr))) {
            cachedVertex.Reset();
            cachedPixel.Reset();
        }
    });
    vertex = cachedVertex;
    pixel = cachedPixel;
    return vertex && pixel;
}

bool Buffer(ID3D12Device* device, UINT64 size, ID3D12Resource** result) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_UPLOAD;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = size;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
        D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(result)));
}

void Transition(ID3D12GraphicsCommandList* list, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list->ResourceBarrier(1, &barrier);
}

}

void GpuDrawBatch::SetFont(NativeFont* font) {
    if (font == font_) return;
    font_ = font;
    glyphRevision_ = NextGlyphRevision();
    glyphs_.clear();
    glyphX_ = glyphY_ = glyphRowHeight_ = 0;
}

void GpuDrawBatch::Begin(NativeFont* font) {
    SetFont(font);
    if (glyphY_ + glyphRowHeight_ > AtlasHeight / 2) {
        glyphRevision_ = NextGlyphRevision();
        glyphs_.clear();
        glyphX_ = glyphY_ = glyphRowHeight_ = 0;
    }
    instances_.clear();
    // 混合模式每帧回到默认值，避免上一帧的模式泄漏到本帧。
    // The blend mode returns to its default every frame so a previous frame's mode never leaks into this one.
    blend_ = BlendMode::Normal;
    imageX_ = imageRowHeight_ = 0;
    imageY_ = AtlasHeight;
    glyphRows_ = 0;
    acceptedAll_ = true;
    // 每帧从空裁剪栈开始；页面在帧内向内压入并在结束前弹出。
    // Every frame starts with an empty clip stack; a page pushes within the frame and pops before it ends.
    clipStates_.clear();
}

bool GpuDrawBatch::Allocate(unsigned width, unsigned height, Region& region) {
    if (!width || !height || width > AtlasWidth - 2 || height > AtlasHeight - 2) return false;
    const unsigned tileW = width + 2, tileH = height + 2;
    if (allocatingImage_) {
        if (imageX_ + tileW > AtlasWidth || tileH > imageRowHeight_) {
            if (tileH > imageY_ || imageY_ - tileH < glyphY_ + glyphRowHeight_) return false;
            imageY_ -= tileH;
            imageRowHeight_ = tileH;
            imageX_ = 0;
        }
        region = {imageX_ + 1, imageY_ + 1, width, height};
        imageX_ += tileW;
    } else {
        if (glyphX_ + tileW > AtlasWidth) {
            glyphY_ += glyphRowHeight_;
            glyphX_ = glyphRowHeight_ = 0;
        }
        if (glyphY_ + tileH > imageY_) return false;
        region = {glyphX_ + 1, glyphY_ + 1, width, height};
        glyphX_ += tileW;
        glyphRowHeight_ = (std::max)(glyphRowHeight_, tileH);
    }
    if (atlas_.empty()) atlas_.resize(size_t(kAtlasPitch) * AtlasHeight);
    for (unsigned y = region.y - 1; y <= region.y + height; ++y)
        std::memset(atlas_.data() + size_t(y) * kAtlasPitch + (region.x - 1) * 4, 0, tileW * 4);
    return true;
}

void GpuDrawBatch::Quad(float left, float top, float right, float bottom, CrimsonColorRGBA color,
                       float kind, float stroke, float radius, const Region* region, const CrimsonDrawCommand* clip) {
    Instance instance{{left, top, right, bottom},
        {color.r / 255.f, color.g / 255.f, color.b / 255.f, color.a / 255.f},
        {kind, stroke, radius, 0.f}, {}, {}};
    if (region) {
        instance.texture[0] = float(region->x) / AtlasWidth;
        instance.texture[1] = float(region->y) / AtlasHeight;
        instance.texture[2] = float(region->x + region->width) / AtlasWidth;
        instance.texture[3] = float(region->y + region->height) / AtlasHeight;
        if (clip) {
            glyphRows_ = (std::max)(glyphRows_, region->y + region->height + 1);
            instance.clip[0] = clip->left;
            instance.clip[1] = clip->top;
            instance.clip[2] = clip->right;
            instance.clip[3] = clip->bottom;
        }
    }
    // 混合模式随实例携带，落在参数块唯一空闲的第四个 float 上，实例布局不变。
    // The blend mode rides with the instance in the parameter block's only unused fourth float, so the layout
    // does not change.
    instance.params[3] = float(static_cast<std::uint32_t>(blend_));
    instances_.push_back(instance);
}

bool GpuDrawBatch::AddShape(const CrimsonDrawCommand& command) {
    const bool line = command.kind == CRIMSON_DRAW_LINE;
    const bool ellipse = command.kind == CRIMSON_DRAW_ELLIPSE || command.kind == CRIMSON_DRAW_FILL_ELLIPSE;
    const bool stroke = line || command.kind == CRIMSON_DRAW_RECT ||
        command.kind == CRIMSON_DRAW_ROUNDED_RECT || command.kind == CRIMSON_DRAW_ELLIPSE;
    const bool rounded = command.kind == CRIMSON_DRAW_ROUNDED_RECT || command.kind == CRIMSON_DRAW_FILL_ROUNDED_RECT;
    const float radius = rounded ? (std::min)(command.radius, .5f * (std::min)(
        command.right - command.left, command.bottom - command.top)) : 0.f;
    Quad(command.left, command.top, command.right, command.bottom, command.color,
         line ? 2.f : ellipse ? 1.f : 0.f,
         stroke ? (command.stroke_width > 0 ? command.stroke_width : 1.f) : 0.f, radius);
    return true;
}

bool GpuDrawBatch::AddImage(const CrimsonDrawCommand& command) {
    const unsigned width = command.pixel_width, height = command.pixel_height;
    if (!command.pixels || uint64_t(width) * 4 > command.stride ||
        uint64_t(command.stride) * height > command.byte_count) return false;
    Region region{};
    allocatingImage_ = true;
    const bool allocated = Allocate(width, height, region);
    allocatingImage_ = false;
    if (!allocated) return false;
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(atlas_.data() + size_t(region.y + y) * kAtlasPitch + region.x * 4,
                    command.pixels + size_t(y) * command.stride, size_t(width) * 4);
    Quad(command.left, command.top, command.right, command.bottom, {255,255,255,255}, 3, 0, 0, &region);
    return true;
}

// 渐变命令复用既有 Gradient 发射器：包围框取命令边界，色标与轴向取追加字段。
// Gradient commands reuse the existing Gradient emitter, taking bounds from the command and the second stop and
// axis from the appended fields.
bool GpuDrawBatch::AddGradient(const CrimsonDrawCommand& command) {
    const auto* paint = command.paint;
    const bool configured = paint && paint->struct_size >= offsetof(CrimsonDrawPaint, layer);
    if (configured && (paint->gradient_mode < CRIMSON_GRADIENT_AXIS ||
        paint->gradient_mode > CRIMSON_GRADIENT_CONIC ||
        paint->gradient_tiling < CRIMSON_GRADIENT_CLAMP || paint->gradient_tiling > CRIMSON_GRADIENT_MIRROR ||
        !std::isfinite(paint->gradient_angle) || !std::isfinite(paint->gradient_repeat_scale) ||
        !std::isfinite(paint->gradient_repeat_offset))) return false;

    const auto start = instances_.size();
    if (!Gradient(command.left, command.top, command.right, command.bottom,
                  command.color, command.color_secondary, command.gradient_vertical != 0.f)) return false;
    if (!configured || instances_.size() == start) return true;

    auto& parameters = instances_.back().uvBasis;
    parameters[0] = float(paint->gradient_mode);
    parameters[1] = std::remainder(paint->gradient_angle, 6.283185307f);
    if (paint->gradient_tiling != CRIMSON_GRADIENT_CLAMP) {
        const float scale = paint->gradient_repeat_scale > 0 ? paint->gradient_repeat_scale : 1.f;
        parameters[2] = paint->gradient_tiling == CRIMSON_GRADIENT_MIRROR ? -scale : scale;
    }
    parameters[3] = paint->gradient_repeat_offset;
    return true;
}

// 路径命令：校验已在 Valid 完成，这里只把 ABI 点集搬进本地数组后走与宿主相同的展开发射。
// Path commands are validated by Valid already; this only moves the ABI point set into a local array and takes the
// same expansion the host drawing target uses.
bool GpuDrawBatch::AddPath(const CrimsonDrawCommand& command) {
    Point points[CRIMSON_DRAW_MAX_PATH_POINTS]{};
    const unsigned count = command.path_point_count;
    // 尾字段允许与首点重复的闭合点，入口处去重，避免零长度线段。
    // The trailing fields may repeat the first point to close the loop, so duplicates are dropped here to keep
    // zero-length segments out.
    unsigned used = 0;
    for (unsigned i = 0; i < count; ++i) {
        const Point point{command.path_points[i].x, command.path_points[i].y};
        const bool closes = command.kind == CRIMSON_DRAW_PATH_FILL && used > 1 && SamePoint(points[0], point);
        if (!closes && (used == 0 || !SamePoint(points[used - 1], point))) points[used++] = point;
    }
    if (command.kind == CRIMSON_DRAW_PATH_STROKE)
        return StrokePath(points, used, command.color, command.stroke_width, false, nullptr);
    return FillPath(points, used, command.color, nullptr);
}

bool GpuDrawBatch::Triangle(const Point& p0, const Point& p1, const Point& p2, CrimsonColorRGBA color,
                           const Rect* clip) {
    if (!std::isfinite(p0.x) || !std::isfinite(p0.y) || !std::isfinite(p1.x) || !std::isfinite(p1.y) ||
        !std::isfinite(p2.x) || !std::isfinite(p2.y)) return acceptedAll_ = false;
    // 零面积三角形覆盖不到像素：跳过而不占实例预算，退化的三角化结果因此免费。
    // A zero-area triangle cannot cover a pixel, so it is skipped without spending an instance; degenerate
    // triangulation output is therefore free.
    if (std::fabs((p1.x - p0.x) * (p2.y - p0.y) - (p1.y - p0.y) * (p2.x - p0.x)) <= kCrossEpsilon) return true;
    if (instances_.size() >= MaxInstances) return acceptedAll_ = false;
    Instance instance{{p0.x, p0.y, p1.x, p1.y},
        {color.r / 255.f, color.g / 255.f, color.b / 255.f, color.a / 255.f},
        {7.f, p2.x, p2.y, 0.f}, {}, {}};
    if (clip) {
        instance.clip[0] = clip->left;
        instance.clip[1] = clip->top;
        instance.clip[2] = clip->right;
        instance.clip[3] = clip->bottom;
    }
    // 混合模式随实例携带，落在参数块唯一空闲的第四个 float 上，实例布局不变。
    // The blend mode rides with the instance in the parameter block's only unused fourth float, so the layout
    // does not change.
    instance.params[3] = float(static_cast<std::uint32_t>(blend_));
    instances_.push_back(instance);
    return true;
}

bool GpuDrawBatch::FillPath(const Point* points, unsigned count, CrimsonColorRGBA color, const Rect* clip) {
    if (!points || count < 3 || count > kMaxBatchPathPoints) return acceptedAll_ = false;
    for (unsigned i = 0; i < count; ++i)
        if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y)) return acceptedAll_ = false;
    // 非简单多边形（自相交、退化边）无法耳切：以首个顶点为轴的扇形覆盖同一顶点序列。
    // 形状保持连续，重叠区域由三角形叠加得到，符合非零环绕的视觉结果。
    // A non-simple polygon (self-intersecting, degenerate edges) cannot be ear clipped: a fan around the first
    // vertex covers the same vertex sequence, so the shape stays continuous and overlaps accumulate exactly as
    // the nonzero winding rule looks.
    const auto emitFan = [&] {
        for (unsigned i = 1; i + 1 < count; ++i)
            if (!Triangle(points[0], points[i], points[i + 1], color, clip)) return false;
        return true;
    };
    if (count > kSimpleTestLimit) {
        // 大路径只做耳切；卡住时同样退化到扇形，把 O(n²) 的简单性判定挡在帧预算之外。
        // A large path is ear clipped alone; a stall still degrades to the fan, keeping the O(n²) simplicity test off
        // the frame budget.
        const auto large = EarClip(points, count);
        if (large.empty()) return emitFan();
        for (std::size_t i = 0; i + 2 < large.size(); i += 3)
            if (!Triangle(points[large[i]], points[large[i + 1]], points[large[i + 2]], color, clip)) return false;
        return true;
    }
    if (!SimplePolygon(points, count)) return emitFan();
    const auto triangles = EarClip(points, count);
    if (triangles.empty()) return emitFan();
    for (std::size_t i = 0; i + 2 < triangles.size(); i += 3)
        if (!Triangle(points[triangles[i]], points[triangles[i + 1]], points[triangles[i + 2]], color, clip))
            return false;
    return true;
}

bool GpuDrawBatch::StrokePath(const Point* points, unsigned count, CrimsonColorRGBA color, float stroke,
                             bool closed, const Rect* clip) {
    if (!points || count < 2 || count > kMaxBatchPathPoints) return acceptedAll_ = false;
    if (!std::isfinite(stroke) || stroke < 0.0f) return acceptedAll_ = false;
    for (unsigned i = 0; i < count; ++i)
        if (!std::isfinite(points[i].x) || !std::isfinite(points[i].y)) return acceptedAll_ = false;
    // 0 视为 1 像素，与既有 DrawLine 与图形实例的描边约定一致。
    // Zero becomes one pixel, matching the existing DrawLine and shape-instance stroke convention.
    const float width = stroke > 0.0f ? stroke : 1.0f;
    const float radius = width * 0.5f;
    // 闭合的两点路径只有一条边：重复一遍会画出两条重合线段并重复混合。
    // A closed two-point path has one edge; repeating it would draw two coincident segments and blend twice.
    const unsigned edges = closed && count > 2 ? count : count - 1;
    for (unsigned i = 0; i < edges; ++i) {
        const Point& a = points[i];
        const Point& b = points[(i + 1) % count];
        if (SamePoint(a, b)) continue;
        // 线段沿用既有的 kind 2：两个后端都对它做解析抗锯齿。
        // Segments reuse the existing kind 2, which both backends antialias analytically.
        if (!Shape({a.x, a.y, b.x, b.y}, color, 2.f, width, 0.f, clip)) return false;
    }
    const auto disc = [&](const Point& center) {
        return Shape({center.x - radius, center.y - radius, center.x + radius, center.y + radius},
                     color, 1.f, 0.f, 0.f, clip);
    };
    // 内部顶点的圆头连接：闭合路径的每个顶点都是内部顶点。
    // Round joins on interior vertices; every vertex of a closed path is an interior vertex.
    for (unsigned i = closed ? 0u : 1u; i < count - (closed ? 0u : 1u); ++i)
        if (!disc(points[i])) return false;
    // 开放路径两端的圆头端帽：与连接同形，因此接缝与端点都不会露出缺口。
    // Round caps at both ends of an open path: the same shape as a join, so neither joint nor end shows a gap.
    if (!closed && (!disc(points[0]) || !disc(points[count - 1]))) return false;
    return true;
}

void GpuDrawBatch::PutGlyph(const Region& region, const GlyphMask& mask) {
    glyphRevision_ = NextGlyphRevision();
    for (unsigned y = 0; y < mask.height; ++y) {
        auto* row = atlas_.data() + size_t(region.y + y) * kAtlasPitch + region.x * 4;
        for (unsigned x = 0; x < mask.width; ++x) {
            const auto alpha = mask.coverage[size_t(y) * mask.width + x];
            std::memset(row + x * 4, alpha, 4);
        }
    }
}

bool GpuDrawBatch::AddText(const CrimsonDrawCommand& command) {
    if (!font_) return false;
    const CrimsonDrawTextParams defaults{18.f, nullptr, 0, 0, 0, nullptr};
    const auto& style = command.text_style ? *command.text_style : defaults;
    std::string converted;
    std::string_view text;
    if (command.kind == CRIMSON_DRAW_TEXT_UTF8) {
        if (!command.utf8) return false;
        const size_t length = strnlen(command.utf8, 65537);
        if (length > 65536) return false;
        text = {command.utf8, length};
    } else {
        if (!command.wide) return false;
        const size_t length = wcsnlen(command.wide, 16385);
        if (length > 16384) return false;
        if (length) {
            const int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, command.wide,
                static_cast<int>(length), nullptr, 0, nullptr, nullptr);
            if (size <= 0) return false;
            converted.resize(size);
            if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, command.wide, static_cast<int>(length),
                                    converted.data(), size, nullptr, nullptr)) return false;
        }
        text = converted;
    }
    const float fontSize = style.font_size > 0 ? style.font_size : defaults.font_size;
    if (!std::isfinite(fontSize) || fontSize < 1.f || fontSize > 512.f) return false;
    const float line = fontSize * 1.2f;
    const auto lineCount = 1 + std::count(text.begin(), text.end(), '\n');
    const float freeHeight = (std::max)(0.f, command.bottom - command.top - line * float(lineCount));
    float top = command.top + freeHeight * (style.paragraph_alignment == 1 ? .5f : style.paragraph_alignment == 2 ? 1.f : 0.f);
    while (!text.empty() && top < command.bottom) {
        const size_t end = text.find('\n');
        auto segment = text.substr(0, end);
        if (!segment.empty() && segment.back() == '\r') segment.remove_suffix(1);
        if (!TextLine(segment, command, style, top, fontSize)) return false;
        if (end == std::string_view::npos) break;
        text.remove_prefix(end + 1);
        top += line;
    }
    return true;
}

bool GpuDrawBatch::TextLine(std::string_view text, const CrimsonDrawCommand& command,
                           const CrimsonDrawTextParams& style, float top, float fontSize) {
    if (!font_->ShapeLine(text, fontSize, shaped_)) return false;
    float advance = 0;
    for (const auto& glyph : shaped_) advance += glyph.advance;
    const float freeWidth = (std::max)(0.f, command.right - command.left - advance);
    const float x = command.left + freeWidth * (style.text_alignment == 1 ? .5f : style.text_alignment == 2 ? 1.f : 0.f);
    const float baseline = top + fontSize;
    const auto color = style.color ? *style.color : CrimsonColorRGBA{255,255,255,255};
    for (const auto& glyph : shaped_) {
        const auto key = (uint64_t(std::lround(fontSize * 64.f)) << 32) | glyph.index;
        auto entry = glyphs_.find(key);
        if (entry == glyphs_.end()) {
            GlyphMask mask;
            if (!font_->Rasterize(glyph.index, fontSize, mask)) return false;
            Region region{};
            if (!mask.width || !mask.height) continue;
            if (!Allocate(mask.width, mask.height, region)) return false;
            PutGlyph(region, mask);
            entry = glyphs_.emplace(key, CachedGlyph{region, mask.left, mask.top}).first;
        }
        const auto& cached = entry->second;
        const auto& region = cached.region;
        const float glyphX = x + glyph.x + float(cached.left);
        const float glyphY = baseline + glyph.y - float(cached.top);
        if (glyphX >= command.right || glyphY >= command.bottom) continue;
        if (instances_.size() + (style.shadowed ? 2 : 1) > MaxInstances) return false;
        if (style.shadowed)
            Quad(glyphX+2, glyphY+2, glyphX+2+float(region.width), glyphY+2+float(region.height),
                 {24,24,24,color.a}, 4, 0, 0, &region, &command);
        Quad(glyphX, glyphY, glyphX+float(region.width), glyphY+float(region.height), color, 4, 0, 0, &region, &command);
    }
    return true;
}

// 给刚追加的实例盖当前裁剪框：自身没有裁剪框的直接取当前框，已有裁剪框的取两者的交集。
// 着色器只在 clip.z 大于 clip.x 时裁剪，因此零框等于不裁剪，而空框天然把内容全部丢掉。
// Stamp the active clip box onto the instances just appended: one without a box of its own takes the active box and
// one that already has a box takes the intersection. The shader clips only while clip.z is above clip.x, so a zero box
// means no clipping and an empty box hides its content by construction.
void GpuDrawBatch::ApplyClipState(std::size_t first) {
    if (clipStates_.empty()) return;
    const Rect& clip = clipStates_.back();
    for (std::size_t i = first; i < instances_.size(); ++i) {
        auto& instance = instances_[i];
        const bool own = instance.clip[2] > instance.clip[0] && instance.clip[3] > instance.clip[1];
        instance.clip[0] = own ? (std::max)(instance.clip[0], clip.left) : clip.left;
        instance.clip[1] = own ? (std::max)(instance.clip[1], clip.top) : clip.top;
        instance.clip[2] = own ? (std::min)(instance.clip[2], clip.right) : clip.right;
        instance.clip[3] = own ? (std::min)(instance.clip[3], clip.bottom) : clip.bottom;
    }
}

bool GpuDrawBatch::Append(const CrimsonDrawCommand* commands, std::uint32_t count) {
    if (!commands || !count || count > CRIMSON_DRAW_MAX_COMMANDS) return acceptedAll_ = false;
    const size_t begin = instances_.size();
    const size_t clipBegin = clipStates_.size();
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& c = commands[i];
        if (!Valid(c) || instances_.size() >= MaxInstances) {
            instances_.resize(begin);
            clipStates_.resize(clipBegin);
            return acceptedAll_ = false;
        }
        // 裁剪状态不产生实例，只改变其后的绘制；空栈上的弹出被忽略，与头文件说明一致。
        // The clip state produces no instance and only affects the drawing that follows; a pop on an empty stack is
        // ignored, as the header documents.
        if (c.kind == CRIMSON_DRAW_STATE_CLIP) {
            const Rect box{c.left, c.top, c.right, c.bottom};
            if (clipStates_.empty()) {
                clipStates_.push_back(box);
            } else {
                const Rect& previous = clipStates_.back();
                clipStates_.push_back(Rect{(std::max)(previous.left, box.left), (std::max)(previous.top, box.top),
                                           (std::min)(previous.right, box.right), (std::min)(previous.bottom, box.bottom)});
            }
            continue;
        }
        if (c.kind == CRIMSON_DRAW_STATE_POP) {
            if (!clipStates_.empty()) clipStates_.pop_back();
            continue;
        }
        // 空裁剪把框内内容全部裁掉：命令本身合法，但没有像素落在框内，因此不产生实例。
        // An empty clip hides everything inside it: the command is valid but no pixel lands inside the box, so it
        // produces no instance.
        if (!clipStates_.empty() && clipStates_.back().Empty()) continue;
        const size_t first = instances_.size();
        if (!(c.kind == CRIMSON_DRAW_FILL_RECT_GRADIENT ? AddGradient(c) :
              c.kind == CRIMSON_DRAW_BGRA ? AddImage(c) :
              c.kind == CRIMSON_DRAW_PATH_FILL || c.kind == CRIMSON_DRAW_PATH_STROKE ? AddPath(c) :
              c.kind <= CRIMSON_DRAW_TEXT_WIDE ? AddText(c) : AddShape(c))) {
            instances_.resize(begin);
            clipStates_.resize(clipBegin);
            return acceptedAll_ = false;
        }
        ApplyClipState(first);
    }
    return true;
}

bool GpuDrawBatch::Gradient(float left, float top, float right, float bottom,
                            CrimsonColorRGBA start, CrimsonColorRGBA end, bool vertical) {
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom))
        return acceptedAll_ = false;
    if (right <= left || bottom <= top) return true;
    if (instances_.size() >= MaxInstances) return acceptedAll_ = false;
    Instance instance{{left, top, right, bottom},
        {start.r / 255.f, start.g / 255.f, start.b / 255.f, start.a / 255.f},
        {5.f, 0.f, vertical ? 1.f : 0.f, 0.f},
        {end.r / 255.f, end.g / 255.f, end.b / 255.f, end.a / 255.f}, {}};
    // 混合模式随实例携带，落在参数块唯一空闲的第四个 float 上，实例布局不变。
    // The blend mode rides with the instance in the parameter block's only unused fourth float, so the layout
    // does not change.
    instance.params[3] = float(static_cast<std::uint32_t>(blend_));
    instances_.push_back(instance);
    return true;
}

bool GpuDrawBatch::AddUiBitmap(std::uint64_t id, const std::uint8_t* pixels, unsigned width, unsigned height,
                               unsigned stride, std::uint64_t revision) {
    if (!id || !pixels || !width || !height || width > UiAtlasWidth || height > UiAtlasHeight) return false;
    if (std::uint64_t(width) * 4 > stride) return false;
    auto found = images_.find(id);
    if (found != images_.end() && found->second.revision == revision) return true;
    if (uiAtlas_.empty()) uiAtlas_.resize(size_t(UiAtlasWidth) * UiAtlasHeight * 4);
    // 货架式分配：行内递增，行满换行；整张放不下时清空重排，下一帧重新登记。
    // Shelf packing: advance within a row, wrap when full, and repack from scratch when nothing fits.
    const auto allocate = [&](Region& region) {
        if (uiX_ + width > UiAtlasWidth) {
            uiY_ += uiRowHeight_;
            uiX_ = 0;
            uiRowHeight_ = 0;
        }
        if (uiY_ + height > UiAtlasHeight) return false;
        region = {uiX_, uiY_, width, height};
        uiX_ += width;
        uiRowHeight_ = (std::max)(uiRowHeight_, height);
        return true;
    };
    Region region{};
    if (!allocate(region)) {
        images_.clear();
        uiX_ = uiY_ = uiRowHeight_ = 0;
        std::fill(uiAtlas_.begin(), uiAtlas_.end(), 0);
        ++uiRevision_;
        if (!allocate(region)) return false;
    }
    for (unsigned y = 0; y < height; ++y)
        std::memcpy(uiAtlas_.data() + (size_t(region.y + y) * UiAtlasWidth + region.x) * 4,
                    pixels + size_t(y) * stride, size_t(width) * 4);
    images_[id] = CachedImage{region, revision};
    ++uiRevision_;
    return true;
}

bool GpuDrawBatch::UiQuad(std::uint64_t id, float left, float top, float right, float bottom,
                          const Rect& source, CrimsonColorRGBA tint, const Rect& clip) {
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) || !std::isfinite(bottom))
        return acceptedAll_ = false;
    if (right <= left || bottom <= top) return true;
    const auto found = images_.find(id);
    if (found == images_.end()) return false;
    if (instances_.size() >= MaxInstances) return acceptedAll_ = false;
    const auto& region = found->second.region;
    const float u0 = (float(region.x) + (std::max)(0.0f, source.left)) / UiAtlasWidth;
    const float v0 = (float(region.y) + (std::max)(0.0f, source.top)) / UiAtlasHeight;
    const float u1 = (float(region.x) + (std::min)(float(region.width), source.right)) / UiAtlasWidth;
    const float v1 = (float(region.y) + (std::min)(float(region.height), source.bottom)) / UiAtlasHeight;
    Instance instance{{left, top, right, bottom},
        {tint.r / 255.f, tint.g / 255.f, tint.b / 255.f, tint.a / 255.f},
        {6.f, 0.f, 0.f, 0.f},
        {u0, v0, u1, v1},
        {clip.left, clip.top, clip.right, clip.bottom},
        {}};
    // 混合模式随实例携带，落在参数块唯一空闲的第四个 float 上，实例布局不变。
    // The blend mode rides with the instance in the parameter block's only unused fourth float, so the layout
    // does not change.
    instance.params[3] = float(static_cast<std::uint32_t>(blend_));
    instances_.push_back(instance);
    return true;
}

// 旋转位图：四个角按真实位置给出，实例携带从角点出发的两条边向量，着色器据此前推与反解 uv。
// 贴图块与 UiQuad 完全一致，因此同一张位图在旋转前后取到同样的像素。
// A rotated bitmap takes its four real corners; the instance carries the two edge vectors from the corner, and the
// shader both places vertices and solves uv from them. The atlas block matches UiQuad exactly, so one bitmap reads
// the same texels before and after a rotation.
bool GpuDrawBatch::UiQuadCorners(std::uint64_t id, const Point& topLeft, const Point& topRight,
                                 const Point& bottomRight, const Point& bottomLeft, const Rect& source,
                                 CrimsonColorRGBA tint, const Rect& clip) {
    const Point* corners[4]{&topLeft, &topRight, &bottomRight, &bottomLeft};
    for (const Point* corner : corners)
        if (!std::isfinite(corner->x) || !std::isfinite(corner->y)) return acceptedAll_ = false;
    const auto found = images_.find(id);
    if (found == images_.end()) return false;
    // 退化四边形（零边或两边共线）覆盖不到像素，直接跳过。
    // A degenerate quad — a zero edge or two collinear edges — covers no pixels, so it is skipped.
    const float ux = topRight.x - topLeft.x, uy = topRight.y - topLeft.y;
    const float vx = bottomLeft.x - topLeft.x, vy = bottomLeft.y - topLeft.y;
    if (std::fabs(ux * vy - uy * vx) <= 1.0e-6f) return true;
    if (instances_.size() >= MaxInstances) return acceptedAll_ = false;
    const auto& region = found->second.region;
    const float u0 = (float(region.x) + (std::max)(0.0f, source.left)) / UiAtlasWidth;
    const float v0 = (float(region.y) + (std::max)(0.0f, source.top)) / UiAtlasHeight;
    const float u1 = (float(region.x) + (std::min)(float(region.width), source.right)) / UiAtlasWidth;
    const float v1 = (float(region.y) + (std::min)(float(region.height), source.bottom)) / UiAtlasHeight;
    // bounds 只记录四角的包围框，供裁剪与统计使用；几何来自角点与基底。
    // bounds records only the corner bounding box for clipping and bookkeeping; the geometry comes from the corners
    // and the basis.
    const float left = (std::min)((std::min)(topLeft.x, topRight.x), (std::min)(bottomRight.x, bottomLeft.x));
    const float right = (std::max)((std::max)(topLeft.x, topRight.x), (std::max)(bottomRight.x, bottomLeft.x));
    const float top = (std::min)((std::min)(topLeft.y, topRight.y), (std::min)(bottomRight.y, bottomLeft.y));
    const float bottom = (std::max)((std::max)(topLeft.y, topRight.y), (std::max)(bottomRight.y, bottomLeft.y));
    Instance instance{{left, top, right, bottom},
        {tint.r / 255.f, tint.g / 255.f, tint.b / 255.f, tint.a / 255.f},
        {6.f, 0.f, 0.f, 0.f},
        {u0, v0, u1, v1},
        {clip.left, clip.top, clip.right, clip.bottom},
        {ux, uy, vx, vy}};
    // 混合模式随实例携带，落在参数块唯一空闲的第四个 float 上，实例布局不变。
    // The blend mode rides with the instance in the parameter block's only unused fourth float, so the layout
    // does not change.
    instance.params[3] = float(static_cast<std::uint32_t>(blend_));
    instances_.push_back(instance);
    return true;
}

bool GpuDrawBatch::AddLayout(const TextLayout& layout, float originX, float originY, float scale,
                             CrimsonColorRGBA color, const Rect& clip, int decoration) {
    if (!fonts_ || !layout.Valid()) return false;
    if (!std::isfinite(scale) || scale <= 0.f || scale > 16.f) return false;
    const float size = layout.Size() * scale;
    if (!std::isfinite(size) || size < 1.f || size > 512.f) return false;
    // 阴影与描边复用同一份排版，只改变偏移与颜色；描边按四向平移叠加。
    // Shadow and stroke reuse one layout and only change the offset and colour; the stroke layers four shifted copies.
    static constexpr float kShadow[1][2] = {{2.0f, 2.0f}};
    static constexpr float kStroke[4][2] = {{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f}};
    CrimsonDrawCommand clipCommand{};
    clipCommand.left = clip.left;
    clipCommand.top = clip.top;
    clipCommand.right = clip.right;
    clipCommand.bottom = clip.bottom;

    const auto emit = [&](float offsetX, float offsetY, CrimsonColorRGBA tint) {
        for (const auto& line : layout.Lines()) {
            const float baseline = originY + (line.top + line.baseline) * scale + offsetY;
            for (const auto& placed : line.glyphs) {
                NativeFont* face = fonts_->Font(placed.font);
                if (!face) continue;
                const std::uint64_t key = (std::uint64_t(placed.font) << 56) |
                    (std::uint64_t(std::lround(size * 64.f)) << 32) | placed.index;
                auto entry = glyphs_.find(key);
                if (entry == glyphs_.end()) {
                    GlyphMask mask;
                    if (!face->Rasterize(placed.index, size, mask)) return false;
                    if (!mask.width || !mask.height) continue;
                    Region region{};
                    if (!Allocate(mask.width, mask.height, region)) return false;
                    PutGlyph(region, mask);
                    entry = glyphs_.emplace(key, CachedGlyph{region, mask.left, mask.top}).first;
                }
                const auto& cached = entry->second;
                const auto& region = cached.region;
                const float glyphX = originX + (line.x + placed.x) * scale + float(cached.left) + offsetX;
                const float glyphY = baseline + placed.y - float(cached.top);
                if (glyphX >= clip.right || glyphY >= clip.bottom ||
                    glyphX + float(region.width) <= clip.left || glyphY + float(region.height) <= clip.top) continue;
                if (instances_.size() >= MaxInstances) return false;
                Quad(glyphX, glyphY, glyphX + float(region.width), glyphY + float(region.height),
                     tint, 4, 0, 0, &region, &clipCommand);
            }
        }
        return true;
    };

    // 装饰位：1 阴影、2 描边、4 仅阴影；按阴影、描边、正文的次序绘制。
    // Decoration bits: 1 shadow, 2 stroke, 4 shadow only; drawn as shadow, stroke, body.
    const CrimsonColorRGBA shadow{24, 24, 24, color.a};
    if ((decoration & 1) && !emit(kShadow[0][0], kShadow[0][1], shadow)) return false;
    if (decoration & 4) return true;
    if (decoration & 2) {
        const CrimsonColorRGBA stroke{0, 0, 0, std::uint8_t(102)};
        for (const auto& offset : kStroke) {
            if (!emit(offset[0], offset[1], stroke)) return false;
        }
    }
    return emit(0.0f, 0.0f, color);
}

bool GpuDraw11::Initialize(ID3D11Device* device) {
    if (!device || Ready() || device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) return false;
    ComPtr<ID3DBlob> vertex, pixel;
    if (!DrawShaders(vertex, pixel)) return false;
    GpuDraw11 ready;
    ready.device_ = device;
    if (FAILED(device->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, &ready.vs_)) ||
        FAILED(device->CreatePixelShader(pixel->GetBufferPointer(), pixel->GetBufferSize(), nullptr, &ready.ps_))) return false;
    D3D11_BUFFER_DESC buffer{};
    buffer.ByteWidth = sizeof(GpuDrawBatch::Instance) * GpuDrawBatch::MaxInstances;
    buffer.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    buffer.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    buffer.StructureByteStride = sizeof(GpuDrawBatch::Instance);
    if (FAILED(device->CreateBuffer(&buffer, nullptr, &ready.instances_))) return false;
    D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
    srv.Format = DXGI_FORMAT_UNKNOWN;
    srv.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    srv.Buffer.NumElements = GpuDrawBatch::MaxInstances;
    if (FAILED(device->CreateShaderResourceView(ready.instances_.Get(), &srv, &ready.instancesSrv_))) return false;
    buffer = {};
    buffer.ByteWidth = 16;
    buffer.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (FAILED(device->CreateBuffer(&buffer, nullptr, &ready.constants_))) return false;
    D3D11_SAMPLER_DESC sampler{};
    sampler.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampler.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device->CreateSamplerState(&sampler, &ready.sampler_))) return false;
    // 七种混合模式：颜色与 alpha 使用同一组运算，全部按预乘 alpha 计算。
    // 加色刻意让 alpha 也相加，发光才会在透明目标上留下痕迹；
    // 挖孔、模板与模板内绘制把源项置零或改用目标 alpha，因此不需要读取目标的着色器分支。
    // Seven blend modes with colour and alpha sharing one op, all on premultiplied alpha. Add deliberately
    // accumulates alpha too so a glow leaves a trace on a transparent target, while the cut-out, stencil and
    // draw-inside-stencil modes zero the source term or switch to destination alpha, so no shader branch has
    // to read the destination.
    struct BlendPair {
        D3D11_BLEND source, destination, sourceAlpha, destinationAlpha;
    };
    static const BlendPair kModes[kBlendModeCount] = {
        {D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA},
        {D3D11_BLEND_DEST_COLOR, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA},
        {D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_COLOR, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA},
        {D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_ONE},
        {D3D11_BLEND_ZERO, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_ZERO, D3D11_BLEND_INV_SRC_ALPHA},
        {D3D11_BLEND_ZERO, D3D11_BLEND_SRC_ALPHA, D3D11_BLEND_ZERO, D3D11_BLEND_SRC_ALPHA},
        {D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_ZERO, D3D11_BLEND_DEST_ALPHA, D3D11_BLEND_ZERO}};
    for (unsigned i = 0; i < kBlendModeCount; ++i) {
        D3D11_BLEND_DESC blend{};
        blend.RenderTarget[0] = {TRUE, kModes[i].source, kModes[i].destination, D3D11_BLEND_OP_ADD,
            kModes[i].sourceAlpha, kModes[i].destinationAlpha, D3D11_BLEND_OP_ADD,
            D3D11_COLOR_WRITE_ENABLE_ALL};
        if (FAILED(device->CreateBlendState(&blend, &ready.blends_[i]))) return false;
    }
    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    if (FAILED(device->CreateRasterizerState(&raster, &ready.raster_))) return false;
    *this = std::move(ready);
    return true;
}

bool GpuDraw11::EnsureAtlas() {
    if (atlasSrv_) return true;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = GpuDrawBatch::AtlasWidth;
    desc.Height = GpuDrawBatch::AtlasHeight;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> atlas;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &atlas)) ||
        FAILED(device_->CreateShaderResourceView(atlas.Get(), nullptr, &atlasSrv_))) return false;
    atlas_ = std::move(atlas);
    return true;
}

bool GpuDraw11::EnsureUiAtlas() {
    if (uiAtlasSrv_) return true;
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = GpuDrawBatch::UiAtlasWidth;
    desc.Height = GpuDrawBatch::UiAtlasHeight;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    ComPtr<ID3D11Texture2D> atlas;
    if (FAILED(device_->CreateTexture2D(&desc, nullptr, &atlas)) ||
        FAILED(device_->CreateShaderResourceView(atlas.Get(), nullptr, &uiAtlasSrv_))) return false;
    uiAtlas_ = std::move(atlas);
    return true;
}

bool GpuDraw11::Record(ID3D11DeviceContext* context, ID3D11RenderTargetView* target,
                       unsigned width, unsigned height, const GpuDrawBatch& batch, float sdrWhiteNits) {
    if (!Ready() || !context || !target || !width || !height || !batch.AcceptedAll()) return false;
    if (batch.Instances().empty()) return true;
    const unsigned glyphRows = batch.GlyphRows();
    const unsigned imageStart = batch.ImageFirstRow();
    const bool useAtlas = glyphRows || imageStart < GpuDrawBatch::AtlasHeight;
    if (useAtlas && !EnsureAtlas()) return false;
    // 界面图集常驻：纹理按需创建，内容仅在版本变化时整体重传。
    // The UI atlas is resident: the texture is created on demand and content is re-sent only on a revision change.
    const bool useUiAtlas = !batch.UiAtlas().empty();
    if (useUiAtlas && !EnsureUiAtlas()) return false;
    const D3D11_BOX bufferRange{0, 0, 0,
        static_cast<UINT>(batch.Instances().size() * sizeof(GpuDrawBatch::Instance)), 1, 1};
    context->UpdateSubresource(instances_.Get(), 0, &bufferRange, batch.Instances().data(), 0, 0);
    const bool uploadImages = imageStart < GpuDrawBatch::AtlasHeight;
    const bool uploadGlyphs = glyphRows && (uploadedGlyphRevision_ != batch.GlyphRevision() || glyphRows > uploadedGlyphRows_);
    if (uploadImages || uploadGlyphs) {
        if (uploadImages) {
            // 延迟上下文使用零偏移更新，避免驱动对源指针重复应用纹理偏移。
            // Keep a zero-offset update on deferred contexts to avoid applying the texture offset twice.
            context->UpdateSubresource(atlas_.Get(), 0, nullptr, batch.Atlas().data(), kAtlasPitch, 0);
        } else {
            const D3D11_BOX box{0, 0, 0, GpuDrawBatch::AtlasWidth, glyphRows, 1};
            context->UpdateSubresource(atlas_.Get(), 0, &box, batch.Atlas().data(), kAtlasPitch, 0);
        }
        uploadedGlyphRevision_ = batch.GlyphRevision();
        uploadedGlyphRows_ = glyphRows;
    }
    if (useUiAtlas && uploadedUiRevision_ != batch.UiRevision()) {
        // 整张界面图集一次上传，行距固定为图集宽度乘四字节。
        // Upload the whole UI atlas at once with a fixed row pitch of width times four bytes.
        context->UpdateSubresource(uiAtlas_.Get(), 0, nullptr, batch.UiAtlas().data(), kUiAtlasPitch, 0);
        uploadedUiRevision_ = batch.UiRevision();
    }
    const float constants[]{float(width), float(height), sdrWhiteNits, 0.f};
    context->UpdateSubresource(constants_.Get(), 0, nullptr, constants, 0, 0);
    auto* constantsBuffer = constants_.Get();
    auto* instances = instancesSrv_.Get();
    auto* sampler = sampler_.Get();
    auto* uiAtlas = uiAtlasSrv_.Get();
    ID3D11ShaderResourceView* resources[]{instances, atlasSrv_.Get(), uiAtlas};
    const D3D11_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    context->RSSetViewports(1, &viewport);
    context->RSSetState(raster_.Get());
    context->OMSetBlendState(blends_[0].Get(), nullptr, UINT_MAX);
    context->OMSetRenderTargets(1, &target, nullptr);
    context->IASetInputLayout(nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vs_.Get(), nullptr, 0);
    context->VSSetConstantBuffers(0, 1, &constantsBuffer);
    context->VSSetShaderResources(0, 1, &instances);
    context->PSSetShader(ps_.Get(), nullptr, 0);
    context->PSSetConstantBuffers(0, 1, &constantsBuffer);
    // t2 只在界面图集存在时绑定，其余路径保持原来的两张资源。
    // Bind t2 only when the UI atlas exists; the other paths keep the original two resources.
    context->PSSetShaderResources(0, uiAtlas ? 3 : 2, resources);
    context->PSSetSamplers(0, 1, &sampler);
    // 按混合模式分组提交：相邻实例默认同模式，因此一段连续界面仍然只占一次绘制调用，
    // 每次模式变化只多一次调用；起始实例位置让每段直接落在自己的实例上。
    // Submit in blend groups: adjacent instances share a mode by default, so a continuous stretch of UI still
    // costs one draw call and each mode change costs exactly one more; the start instance location makes every
    // group read its own instances.
    const auto& geometry = batch.Instances();
    unsigned first = 0;
    while (first < geometry.size()) {
        const unsigned mode = static_cast<unsigned>(geometry[first].params[3]);
        unsigned count = 1;
        while (first + count < geometry.size() &&
               static_cast<unsigned>(geometry[first + count].params[3]) == mode) ++count;
        context->OMSetBlendState(blends_[mode < kBlendModeCount ? mode : 0].Get(), nullptr, UINT_MAX);
        context->DrawInstanced(6, static_cast<UINT>(count), 0, first);
        first += count;
    }
    ID3D11ShaderResourceView* empty[3]{};
    context->VSSetShaderResources(0, 1, empty);
    context->PSSetShaderResources(0, 3, empty);
    return true;
}

bool GpuDraw12::Initialize(ID3D12Device* device, DXGI_FORMAT format, unsigned slots) {
    if (!device || !slots || slots > 16 || Ready()) return false;
    ComPtr<ID3DBlob> vs, ps, signature;
    if (!DrawShaders(vs, ps)) return false;
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 1, 0, 0};
    // 第四个根参数暴露 t2，让像素着色器采样常驻界面图集。
    // The fourth root parameter exposes t2 so the pixel shader can sample the resident UI atlas.
    D3D12_DESCRIPTOR_RANGE uiRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 2, 0, 0};
    D3D12_ROOT_PARAMETER params[4]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[0].Descriptor = {0, 0};
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &range};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[2].Constants = {0, 0, 4};
    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[3].DescriptorTable = {1, &uiRange};
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler{};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxAnisotropy = 1;
    sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    const D3D12_ROOT_SIGNATURE_DESC rootDesc{4, params, 1, &sampler, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    if (FAILED(D3D12SerializeRootSignature(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &signature, nullptr))) return false;

    GpuDraw12 ready;
    ready.device_ = device;
    if (FAILED(device->CreateRootSignature(0, signature->GetBufferPointer(), signature->GetBufferSize(),
                                          IID_PPV_ARGS(&ready.root_)))) return false;
    D3D12_GRAPHICS_PIPELINE_STATE_DESC state{};
    state.pRootSignature = ready.root_.Get();
    state.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
    state.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
    state.BlendState.RenderTarget[0] = {TRUE, FALSE, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA,
        D3D12_BLEND_OP_ADD, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_OP_ADD,
        D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
    state.SampleMask = UINT_MAX;
    state.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    state.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    state.RasterizerState.DepthClipEnable = TRUE;
    state.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
    state.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    state.NumRenderTargets = 1;
    state.RTVFormats[0] = format;
    state.SampleDesc.Count = 1;
    // 七种混合模式与 D3D11 的因子表逐项一致，因此两个后端产出同样的像素。
    // Seven blend modes matching the D3D11 factor table entry for entry, so both backends produce the same
    // pixels.
    struct BlendFactors {
        D3D12_BLEND source, destination, sourceAlpha, destinationAlpha;
    };
    static const BlendFactors kModes[kBlendModeCount] = {
        {D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA},
        {D3D12_BLEND_DEST_COLOR, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA},
        {D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_COLOR, D3D12_BLEND_ONE, D3D12_BLEND_INV_SRC_ALPHA},
        {D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE, D3D12_BLEND_ONE},
        {D3D12_BLEND_ZERO, D3D12_BLEND_INV_SRC_ALPHA, D3D12_BLEND_ZERO, D3D12_BLEND_INV_SRC_ALPHA},
        {D3D12_BLEND_ZERO, D3D12_BLEND_SRC_ALPHA, D3D12_BLEND_ZERO, D3D12_BLEND_SRC_ALPHA},
        {D3D12_BLEND_DEST_ALPHA, D3D12_BLEND_ZERO, D3D12_BLEND_DEST_ALPHA, D3D12_BLEND_ZERO}};
    for (unsigned i = 0; i < kBlendModeCount; ++i) {
        state.BlendState.RenderTarget[0] = {TRUE, FALSE, kModes[i].source, kModes[i].destination,
            D3D12_BLEND_OP_ADD, kModes[i].sourceAlpha, kModes[i].destinationAlpha, D3D12_BLEND_OP_ADD,
            D3D12_LOGIC_OP_NOOP, D3D12_COLOR_WRITE_ENABLE_ALL};
        if (FAILED(device->CreateGraphicsPipelineState(&state, IID_PPV_ARGS(&ready.blendPipelines_[i]))))
            return false;
    }
    // 描述符堆比帧槽多一格，最后一格固定为共享界面图集。
    // The descriptor heap has one entry more than the frame slots; the last one holds the shared UI atlas.
    const D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, slots + 1,
                                         D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    if (FAILED(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&ready.descriptors_)))) return false;
    ready.descriptorSize_ = device->GetDescriptorHandleIncrementSize(desc.Type);
    ready.frames_.resize(slots);
    *this = std::move(ready);
    return true;
}

bool GpuDraw12::EnsureFrame(Frame& frame, unsigned slot, bool useAtlas) {
    if (!frame.instances && !Buffer(device_.Get(), sizeof(GpuDrawBatch::Instance) * GpuDrawBatch::MaxInstances,
                                   frame.instances.GetAddressOf())) return false;
    if (useAtlas && !frame.upload &&
        !Buffer(device_.Get(), size_t(kAtlasPitch) * GpuDrawBatch::AtlasHeight, frame.upload.GetAddressOf())) return false;
    // 图集纹理常驻：即使本帧只有渐变或纯色实例，描述符也必须指向有效资源。
    // Keep the atlas resident: the descriptor must reference a live resource even on gradient-only frames.
    if (!frame.atlas) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = GpuDrawBatch::AtlasWidth;
        desc.Height = GpuDrawBatch::AtlasHeight;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&frame.atlas)))) return false;
    }
    auto handle = descriptors_->GetCPUDescriptorHandleForHeapStart();
    handle.ptr += slot * size_t(descriptorSize_);
    D3D12_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    view.Texture2D.MipLevels = 1;
    device_->CreateShaderResourceView(frame.atlas.Get(), &view, handle);
    return true;
}

bool GpuDraw12::EnsureUiAtlas(ID3D12GraphicsCommandList* list, const GpuDrawBatch& batch) {
    // 空图集没有内容可传，仅保证调用安全。
    // An empty atlas has nothing to upload, so the call simply returns.
    if (batch.UiAtlas().empty()) return true;
    if (!list) return false;
    if (!uiAtlas_) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = GpuDrawBatch::UiAtlasWidth;
        desc.Height = GpuDrawBatch::UiAtlasHeight;
        desc.DepthOrArraySize = desc.MipLevels = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&uiAtlas_)))) return false;
        if (!Buffer(device_.Get(), size_t(kUiAtlasPitch) * GpuDrawBatch::UiAtlasHeight,
                    uiUpload_.GetAddressOf())) return false;
        // 描述符写在帧槽之后，帧槽索引因此保持不变。
        // The descriptor sits after the frame slots, so their indices stay unchanged.
        auto handle = descriptors_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += frames_.size() * size_t(descriptorSize_);
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        view.Texture2D.MipLevels = 1;
        device_->CreateShaderResourceView(uiAtlas_.Get(), &view, handle);
    }
    if (uiReady_ && uiRevision_ == batch.UiRevision()) return true;
    // 上传缓冲常驻，整张图集一次复制；版本未变时整段跳过。
    // The upload buffer is resident and the whole atlas is copied at once; the block is skipped while the revision holds.
    void* mapped = nullptr;
    const D3D12_RANGE noRead{};
    if (FAILED(uiUpload_->Map(0, &noRead, &mapped))) return false;
    std::memcpy(mapped, batch.UiAtlas().data(), size_t(kUiAtlasPitch) * GpuDrawBatch::UiAtlasHeight);
    uiUpload_->Unmap(0, nullptr);
    if (uiReady_)
        Transition(list, uiAtlas_.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = uiUpload_.Get();
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, GpuDrawBatch::UiAtlasWidth,
                                     GpuDrawBatch::UiAtlasHeight, 1, kUiAtlasPitch};
    D3D12_TEXTURE_COPY_LOCATION dest{};
    dest.pResource = uiAtlas_.Get();
    list->CopyTextureRegion(&dest, 0, 0, 0, &src, nullptr);
    Transition(list, uiAtlas_.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    uiReady_ = true;
    uiRevision_ = batch.UiRevision();
    return true;
}

bool GpuDraw12::Record(ID3D12GraphicsCommandList* list, unsigned slot, D3D12_CPU_DESCRIPTOR_HANDLE target,
                       unsigned width, unsigned height, const GpuDrawBatch& batch, float sdrWhiteNits) {
    if (!Ready() || !list || slot >= frames_.size() || !width || !height || !batch.AcceptedAll()) return false;
    if (batch.Instances().empty()) return true;
    auto& frame = frames_[slot];
    const unsigned glyphRows = batch.GlyphRows();
    const unsigned imageStart = batch.ImageFirstRow();
    const bool useAtlas = glyphRows || imageStart < GpuDrawBatch::AtlasHeight;
    if (!EnsureFrame(frame, slot, useAtlas)) return false;
    // 共享界面图集在所有帧槽之间复用，仅在本批次的界面内容变化时重传。
    // The shared UI atlas is reused by every frame slot and only re-sent when this batch's UI content changes.
    if (!batch.UiAtlas().empty() && !EnsureUiAtlas(list, batch)) return false;
    void* mapped = nullptr;
    const D3D12_RANGE noRead{};
    const size_t instanceBytes = batch.Instances().size() * sizeof(GpuDrawBatch::Instance);
    if (FAILED(frame.instances->Map(0, &noRead, &mapped))) return false;
    std::memcpy(mapped, batch.Instances().data(), instanceBytes);
    const D3D12_RANGE instancesWritten{0, instanceBytes};
    frame.instances->Unmap(0, &instancesWritten);
    const unsigned uploadGlyphRows = glyphRows &&
        (frame.uploadedGlyphRevision != batch.GlyphRevision() || glyphRows > frame.uploadedGlyphRows)
        ? glyphRows : 0;
    if (uploadGlyphRows || imageStart < GpuDrawBatch::AtlasHeight) {
        if (FAILED(frame.upload->Map(0, &noRead, &mapped))) return false;
        auto copyRows = [&](unsigned start, unsigned end) {
            if (end <= start) return;
            const size_t offset = size_t(kAtlasPitch) * start;
            std::memcpy(static_cast<std::uint8_t*>(mapped) + offset, batch.Atlas().data() + offset,
                        size_t(kAtlasPitch) * (end-start));
        };
        copyRows(0, uploadGlyphRows);
        copyRows(imageStart, GpuDrawBatch::AtlasHeight);
        frame.upload->Unmap(0, nullptr);
        if (frame.initialized)
            Transition(list, frame.atlas.Get(), D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = frame.upload.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        D3D12_TEXTURE_COPY_LOCATION dest{};
        dest.pResource = frame.atlas.Get();
        auto uploadRows = [&](unsigned start, unsigned end) {
            if (end <= start) return;
            src.PlacedFootprint.Offset = UINT64(kAtlasPitch) * start;
            src.PlacedFootprint.Footprint = {DXGI_FORMAT_B8G8R8A8_UNORM, GpuDrawBatch::AtlasWidth, end-start, 1, kAtlasPitch};
            list->CopyTextureRegion(&dest, 0, start, 0, &src, nullptr);
        };
        uploadRows(0, uploadGlyphRows);
        uploadRows(imageStart, GpuDrawBatch::AtlasHeight);
        Transition(list, frame.atlas.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        frame.initialized = true;
        if (uploadGlyphRows) {
            frame.uploadedGlyphRevision = batch.GlyphRevision();
            frame.uploadedGlyphRows = uploadGlyphRows;
        }
    }
    auto heap = descriptors_.Get();
    auto srv = heap->GetGPUDescriptorHandleForHeapStart();
    srv.ptr += slot * size_t(descriptorSize_);
    const D3D12_VIEWPORT viewport{0, 0, float(width), float(height), 0, 1};
    const D3D12_RECT clip{0, 0, LONG(width), LONG(height)};
    const float constants[]{float(width), float(height), sdrWhiteNits, 0.f};
    list->SetDescriptorHeaps(1, &heap);
    list->SetGraphicsRootSignature(root_.Get());
    list->SetPipelineState(blendPipelines_[0].Get());
    list->SetGraphicsRootShaderResourceView(0, frame.instances->GetGPUVirtualAddress());
    list->SetGraphicsRootDescriptorTable(1, srv);
    list->SetGraphicsRoot32BitConstants(2, 4, constants, 0);
    // 界面图集存在时绑定最后一项描述符；其余实例类型不访问 t2。
    // Bind the last descriptor entry once the UI atlas exists; the other instance kinds never touch t2.
    if (uiAtlas_) {
        auto uiSrv = heap->GetGPUDescriptorHandleForHeapStart();
        uiSrv.ptr += frames_.size() * size_t(descriptorSize_);
        list->SetGraphicsRootDescriptorTable(3, uiSrv);
    }
    list->OMSetRenderTargets(1, &target, FALSE, nullptr);
    list->RSSetViewports(1, &viewport);
    list->RSSetScissorRects(1, &clip);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    // 与 D3D11 相同的分组规则：一段连续同模式的实例一次绘制，模式变化时换管线。
    // The same grouping rule as D3D11: one draw for a continuous stretch of equal mode and a pipeline swap on
    // every mode change.
    const auto& geometry = batch.Instances();
    unsigned first = 0;
    while (first < geometry.size()) {
        const unsigned mode = static_cast<unsigned>(geometry[first].params[3]);
        unsigned count = 1;
        while (first + count < geometry.size() &&
               static_cast<unsigned>(geometry[first + count].params[3]) == mode) ++count;
        list->SetPipelineState(blendPipelines_[mode < kBlendModeCount ? mode : 0].Get());
        list->DrawInstanced(6, static_cast<UINT>(count), 0, first);
        first += count;
    }
    return true;
}

}
