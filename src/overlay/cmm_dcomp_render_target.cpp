#include "cmm_dcomp_render_target.h"

#include <atomic>

// 本文件实现 Crimson Route surface 绘制期的 CMM gfx 绘制目标发布。
// This file implements CMM gfx drawing-target publication during Crimson Route surface drawing.
namespace cmm::cr_output {
namespace {

// 目标槽位只在宿主工作线程写入，列表入口只读取已发布快照。
// The target slot is written only on the host worker, while the list entry reads a published snapshot.
struct TargetSlot {
    // 当前 gfx 绘制目标。
    // The current gfx drawing target.
    std::atomic<gfx::Surface*> target{nullptr};
    // 当前透明宿主窗口。
    // The current transparent host window.
    std::atomic<HWND> hostWindow{nullptr};
    // 当前图形设备代次。
    // The current graphics-device generation.
    std::atomic<std::uint64_t> generation{0};
};

TargetSlot g_targetSlot;

} // namespace

bool GetDcompTargetEntry(DcompTargetEntry* entry) noexcept {
    if (!entry) return false;
    entry->target = g_targetSlot.target.load(std::memory_order_acquire);
    entry->hostWindow = g_targetSlot.hostWindow.load(std::memory_order_acquire);
    entry->generation = g_targetSlot.generation.load(std::memory_order_acquire);
    return entry->target != nullptr;
}

void PublishDcompTarget(gfx::Surface* target, HWND hostWindow, std::uint64_t generation) noexcept {
    g_targetSlot.target.store(target, std::memory_order_release);
    g_targetSlot.hostWindow.store(hostWindow, std::memory_order_release);
    g_targetSlot.generation.store(generation, std::memory_order_release);
}

void ClearDcompTarget() noexcept {
    g_targetSlot.target.store(nullptr, std::memory_order_release);
    g_targetSlot.hostWindow.store(nullptr, std::memory_order_release);
}

} // namespace cmm::cr_output
