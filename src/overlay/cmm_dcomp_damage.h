#pragma once

#include "rendering/cmm_gpu_draw.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <vector>

namespace cmm {

// 只保存成功呈现的简单批次。动态图片、滤镜与命名表面可能在实例不变时改变像素。
// Retain only successfully presented simple batches. Transient images, filters and named surfaces can change pixels independently.
class DcompDamage {
    using Batch = rendering::GpuDrawBatch;
    using Instance = Batch::Instance;
    static constexpr std::size_t kMaxBuffers = 4;
    struct Snapshot {
        std::vector<Instance> instances;
        std::uint64_t glyphGeneration = 0;
        std::uint64_t uiRevision = 0;
        bool valid = false;
    };
    Snapshot previous_;
    std::array<Snapshot, kMaxBuffers> buffers_{};

    static bool CanTrack(const Batch& batch) {
        // 限制快照内存，复杂裁剪的顶点和描述符存储在实例之外。
        // Bound snapshot memory. Complex clip vertices and descriptors live outside the instance array.
        return batch.AcceptedAll() && batch.Instances().size() <= 16384 &&
               batch.LayerOperations().empty() && batch.ClipDescriptors().empty() &&
               batch.ImageFirstRow() == Batch::AtlasHeight;
    }

    // 覆盖顶点着色器产生的整个图元，包括描边、抗锯齿留边、旋转位图及三角形第三顶点。
    // Cover all vertices emitted by the vertex shader, including stroke and AA margins, rotated bitmaps and triangle tips.
    static bool Include(RECT& area, const Instance& item, LONG width, LONG height) {
        const auto* b = item.bounds;
        const float kind = item.params[0];
        float l = (std::min)(b[0], b[2]), t = (std::min)(b[1], b[3]);
        float r = (std::max)(b[0], b[2]), d = (std::max)(b[1], b[3]);
        if (kind == 0 || kind == 1 || kind == 2) {
            const float pad = (1.f + std::abs(item.params[1]) * .5f) * (kind == 2 ? 2.f : 1.f);
            l -= pad; t -= pad; r += pad; d += pad;
        } else if (kind == 7 || kind == 8 || kind == 11) {
            l = (std::min)(l, item.params[1]); r = (std::max)(r, item.params[1]);
            t = (std::min)(t, item.params[2]); d = (std::max)(d, item.params[2]);
        } else if (kind == 3 || kind == 6) {
            const auto* v = item.uvBasis;
            l = (std::min)(l, b[0] + (std::min)(0.f, v[0]) + (std::min)(0.f, v[2]));
            r = (std::max)(r, b[0] + (std::max)(0.f, v[0]) + (std::max)(0.f, v[2]));
            t = (std::min)(t, b[1] + (std::min)(0.f, v[1]) + (std::min)(0.f, v[3]));
            d = (std::max)(d, b[1] + (std::max)(0.f, v[1]) + (std::max)(0.f, v[3]));
        } else if (kind != 4 && kind != 5) {
            return false;
        }
        if (!std::isfinite(l) || !std::isfinite(t) || !std::isfinite(r) || !std::isfinite(d)) return false;
        RECT bounds{LONG(std::clamp(std::floor(l), 0.f, float(width))), LONG(std::clamp(std::floor(t), 0.f, float(height))),
                    LONG(std::clamp(std::ceil(r), 0.f, float(width))), LONG(std::clamp(std::ceil(d), 0.f, float(height)))};
        if (!IsRectEmpty(&bounds)) UnionRect(&area, &area, &bounds);
        return true;
    }

    static RECT CompareSnapshot(const Snapshot& snap, const Batch& batch, LONG width, LONG height) {
        const RECT full{0, 0, width, height};
        if (!snap.valid || !CanTrack(batch) || snap.glyphGeneration != batch.GlyphGeneration() ||
            snap.uiRevision != batch.UiUploadRevision()) return full;
        const auto& current = batch.Instances();
        size_t first = 0, oldEnd = snap.instances.size(), newEnd = current.size();
        const auto same = [&](size_t a, size_t b) {
            return std::memcmp(&snap.instances[a], &current[b], sizeof(Instance)) == 0;
        };
        // 跳过共同前后缀，同时包含消失的旧图元和移入的新图元，区域内按原顺序重放全部绘制。
        // Skip common ends. Include both removed and added primitives, then replay every draw in order within the region.
        while (first < oldEnd && first < newEnd && same(first, first)) ++first;
        while (oldEnd > first && newEnd > first && same(oldEnd - 1, newEnd - 1)) { --oldEnd; --newEnd; }
        RECT area{};
        for (size_t i = first; i < oldEnd; ++i)
            if (!Include(area, snap.instances[i], width, height)) return full;
        for (size_t i = first; i < newEnd; ++i)
            if (!Include(area, current[i], width, height)) return full;
        return area;
    }

    static void StoreSnapshot(Snapshot& snap, const Batch& batch) {
        snap.valid = CanTrack(batch);
        if (!snap.valid) return;
        snap.instances = batch.Instances();
        snap.glyphGeneration = batch.GlyphGeneration();
        snap.uiRevision = batch.UiUploadRevision();
    }

public:
    void Invalidate() {
        previous_.valid = false;
        for (auto& buf : buffers_) buf.valid = false;
    }

    RECT Compare(const Batch& batch, LONG width, LONG height) const {
        return CompareSnapshot(previous_, batch, width, height);
    }

    // 对比当前批次与指定后台缓冲上次绘制内容，避免多缓冲翻转链局部呈现残留旧帧像素导致闪烁
    // Compare the current batch against what was last drawn to the given backbuffer to avoid stale pixels on multi-buffer flip chains
    RECT CompareBuffer(std::size_t bufferIndex, const Batch& batch, LONG width, LONG height) const {
        if (bufferIndex >= kMaxBuffers) return RECT{0, 0, width, height};
        return CompareSnapshot(buffers_[bufferIndex], batch, width, height);
    }

    void Presented(const Batch& batch) {
        StoreSnapshot(previous_, batch);
    }

    void PresentedBuffer(std::size_t bufferIndex, const Batch& batch) {
        StoreSnapshot(previous_, batch);
        if (bufferIndex < kMaxBuffers) {
            StoreSnapshot(buffers_[bufferIndex], batch);
        }
    }
};

}
