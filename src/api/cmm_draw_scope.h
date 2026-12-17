#pragma once

#include "crimson_mod_menu_api.h"
#include <cstdint>

namespace cmm::api {
// 只在当前线程的绘制回调中借用目标，嵌套调用退出后恢复。
// Borrow the target only during a render callback on this thread and restore nested scopes.
inline thread_local void* drawTarget = nullptr;

// 同步调用 GPU 命令接收器。作用域退出后恢复上一层，避免跨线程或跨回调借用。
// Invoke the GPU command sink synchronously and restore the prior sink when the scope exits.
struct DrawSink {
    void* context = nullptr;
    bool (*append)(void*, const CrimsonDrawCommand*, uint32_t) = nullptr;
};
inline thread_local DrawSink drawSink;

// 常驻图像像素查询：签名与 rendering::GpuDrawBatch::ImageProvider 逐字一致，实例批次可以把它直接挂成
// 提供者。批次只在某个标识首次出现时问一次，之后每帧只发一条命令。
// Resident image pixel lookup: the signature matches rendering::GpuDrawBatch::ImageProvider verbatim, so an
// instance batch can take it as its provider. The batch asks once per identity, on first use, and costs one
// command per frame afterwards.
// 未知标识返回假并只记录一条错误：整批随之中止，调用方回落到 CRIMSON_DRAW_BGRA。
// An unknown identity returns false and logs one error: the whole batch stops there and the caller falls back to
// CRIMSON_DRAW_BGRA.
bool LookupResidentImage(void* context, std::uint64_t image_id, const std::uint8_t** pixels, unsigned* width,
                         unsigned* height, unsigned* stride, std::uint64_t* revision) noexcept;

// 绘制状态基线：进入作用域时登记目标，退出时回卷模组没有弹出的裁剪、变换、不透明度与图层。
// Drawing-state baseline: registers the target on entry and unwinds any clip, transform, opacity or layer a mod
// left pushed when the scope ends.
void BeginDrawState(void* target);
void EndDrawState();

struct GpuDrawScope {
    DrawSink previous = drawSink;
    explicit GpuDrawScope(DrawSink sink) { drawSink = sink; BeginDrawState(nullptr); }
    ~GpuDrawScope() { EndDrawState(); drawSink = previous; }
    GpuDrawScope(const GpuDrawScope&) = delete;
    GpuDrawScope& operator=(const GpuDrawScope&) = delete;
};
struct DrawScope {
    void* previous = drawTarget;
    explicit DrawScope(void* target) { drawTarget = target; BeginDrawState(target); }
    ~DrawScope() { EndDrawState(); drawTarget = previous; }
    DrawScope(const DrawScope&) = delete;
    DrawScope& operator=(const DrawScope&) = delete;
};
}
