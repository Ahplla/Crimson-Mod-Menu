#pragma once

#include "crimson_mod_menu_api.h"
#include <cstdint>
#include <atomic>

namespace cmm::rendering { class GpuDrawBatch; }

namespace cmm::api {
// “只记录一次”的日志按原因分开：一个原因的一行不会抑制另一个原因的一行。生产环境是每原因每进程一行，
// 单元测试下守卫可复位并带计数，因此每个原因在每个用例里都可观察。
// “Log once” messages are kept apart by reason: one reason's line never suppresses another's. Production emits one
// line per reason per process; under unit tests the guards are resettable and counted, so every reason is
// observable in every test case.
enum class StateLogReason : unsigned {
    ResidentImageLimit,          // create_image 达到登记上限 / create_image hit the registration ceiling
    ResidentImageNoBatch,        // 接收器没有实例批次，放不下常驻图像 / the sink has no instance batch
    ResidentImageUnknownTarget,  // 直通目标上标识未登记 / identity not registered on the direct target
    ResidentImageUnknownProvider,// 提供者查询时标识未登记 / identity unknown when the provider is asked
    OffscreenNeedsBatch,         // 命名离屏表面需要实例批次 / named offscreen surfaces need the instance batch
    LayerFiltersMalformed,       // 畸形滤镜链被整条丢弃 / a malformed filter chain was dropped whole
    Count
};

#ifdef CMM_UNIT_TESTS
// 仅单元测试：每个原因独立的守卫、发出的总行数与最近一次的原因；ResetStateLogs 在每个用例前调用。
// Unit tests only: one guard per reason, the total number of lines emitted and the most recent reason; call
// ResetStateLogs() before each case.
extern std::atomic<unsigned> stateLogGuard[static_cast<unsigned>(StateLogReason::Count)];
extern std::atomic<unsigned> stateLogEntries;
extern std::atomic<unsigned> stateLogLastReason;
void ResetStateLogs();
#endif

// 只在当前线程的绘制回调中借用目标，嵌套调用退出后恢复。
// Borrow the target only during a render callback on this thread and restore nested scopes.
inline thread_local void* drawTarget = nullptr;

// 同步调用 GPU 命令接收器。作用域退出后恢复上一层，避免跨线程或跨回调借用。
// Invoke the GPU command sink synchronously and restore the prior sink when the scope exits.
struct DrawSink {
    void* context = nullptr;
    bool (*append)(void*, const CrimsonDrawCommand*, uint32_t) = nullptr;
    // 接收器背后的实例批次（可选）。适配器只通过这个字段挂常驻图像提供者，绝不从 context 猜类型：
    // context 可以是任意对象（测试里就是一个 int），按批次类型转换它会写坏调用方的栈。
    // 为空表示这个接收器没有图集位置，含 CRIMSON_DRAW_IMAGE 的批次因此整批返回 0 并记录一条日志。
    // The instance batch behind this sink, if any. The adapter attaches the resident image provider through this
    // field only and never guesses a type from context: context may be any object (an int in a test), and casting
    // it to a batch would write through the caller's stack. Null means the sink has no atlas room, so a batch
    // containing CRIMSON_DRAW_IMAGE returns 0 with one logged line.
    cmm::rendering::GpuDrawBatch* batch = nullptr;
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
// 常驻图像版本号查询：仅返回当前 revision（未知返回 0），不复制像素，供批次判断图像是否已被原地更新。
// Resident image revision lookup: returns the current revision (0 if unknown) without copying pixels, so the
// batch can detect in-place updates.
std::uint64_t LookupResidentImageRevision(void* context, std::uint64_t image_id) noexcept;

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

// 当前线程的提交标签：由宿主在调用模组叠加层渲染回调前设置，供 SubmitDrawCommands 绑定到批次。
// Active submission tag for this thread: set by the host around a mod overlay render callback so
// SubmitDrawCommands tags the batch submission.
struct SubmissionTag {
    const char* modId = nullptr;
    const char* layerId = nullptr;
};
inline thread_local SubmissionTag activeSubmissionTag;

struct SubmissionTagScope {
    SubmissionTag previous = activeSubmissionTag;
    SubmissionTagScope(const char* modId, const char* layerId) {
        activeSubmissionTag = {modId, layerId};
    }
    ~SubmissionTagScope() { activeSubmissionTag = previous; }
    SubmissionTagScope(const SubmissionTagScope&) = delete;
    SubmissionTagScope& operator=(const SubmissionTagScope&) = delete;
};
}
