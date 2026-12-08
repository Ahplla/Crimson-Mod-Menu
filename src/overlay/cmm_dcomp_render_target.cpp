#include "cmm_dcomp_render_target.h"

#include <atomic>

// 本文件实现 Crimson Route surface 绘制期的 CMM D2D 目标发布。
// This file implements CMM D2D target publication during Crimson Route surface drawing.
namespace cmm::cr_output {
namespace {

// 目标槽位只在宿主工作线程写入，列表入口只读取已发布快照。
// The target slot is written only on the host worker, while the list entry reads a published snapshot.
struct TargetSlot {
    // 当前 D2D 渲染目标。
    // The current D2D render target.
    std::atomic<ID2D1RenderTarget*> target{nullptr};
    // 当前 DWrite 工厂。
    // The current DWrite factory.
    std::atomic<IDWriteFactory*> writeFactory{nullptr};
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
    entry->writeFactory =
        g_targetSlot.writeFactory.load(std::memory_order_acquire);
    entry->hostWindow = g_targetSlot.hostWindow.load(std::memory_order_acquire);
    entry->generation = g_targetSlot.generation.load(std::memory_order_acquire);
    return entry->target != nullptr;
}

void PublishDcompTarget(ID2D1RenderTarget* target, IDWriteFactory* writeFactory,
                        HWND hostWindow, std::uint64_t generation) noexcept {
    g_targetSlot.target.store(target, std::memory_order_release);
    g_targetSlot.writeFactory.store(writeFactory, std::memory_order_release);
    g_targetSlot.hostWindow.store(hostWindow, std::memory_order_release);
    g_targetSlot.generation.store(generation, std::memory_order_release);
}

void ClearDcompTarget() noexcept {
    g_targetSlot.target.store(nullptr, std::memory_order_release);
    g_targetSlot.writeFactory.store(nullptr, std::memory_order_release);
    g_targetSlot.hostWindow.store(nullptr, std::memory_order_release);
}

} // namespace cmm::cr_output
