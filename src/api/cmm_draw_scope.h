#pragma once

#include "crimson_mod_menu_api.h"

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

struct GpuDrawScope {
    DrawSink previous = drawSink;
    explicit GpuDrawScope(DrawSink sink) { drawSink = sink; }
    ~GpuDrawScope() { drawSink = previous; }
    GpuDrawScope(const GpuDrawScope&) = delete;
    GpuDrawScope& operator=(const GpuDrawScope&) = delete;
};
struct DrawScope {
    void* previous = drawTarget;
    explicit DrawScope(void* target) { drawTarget = target; }
    ~DrawScope() { drawTarget = previous; }
    DrawScope(const DrawScope&) = delete;
    DrawScope& operator=(const DrawScope&) = delete;
};
}
