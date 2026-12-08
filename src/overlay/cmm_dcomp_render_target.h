#pragma once

#include <d2d1.h>
#include <dwrite.h>
#include <windows.h>

#include <cstdint>

// 本文件声明 Crimson Route DirectComposition surface 上的 CMM D2D 渲染目标记录。
// This file declares the CMM D2D render-target record for a Crimson Route DirectComposition surface.
namespace cmm::cr_output {

// 列表条目记录 DComp 绘制对象与设备代次；接口指针只在绘制窗口内借用。
// A list entry records the DComp draw object and device generation; interface pointers are borrowed only during the draw window.
struct DcompTargetEntry {
    // 临时借用的 D2D 渲染目标。
    // The temporarily borrowed D2D render target.
    ID2D1RenderTarget* target = nullptr;
    // 临时借用的 DWrite 工厂。
    // The temporarily borrowed DWrite factory.
    IDWriteFactory* writeFactory = nullptr;
    // 透明宿主窗口。
    // The transparent host window.
    HWND hostWindow = nullptr;
    // 目标所属的图形设备代次。
    // The graphics-device generation that owns the target.
    std::uint64_t generation = 0;
};

// 返回 CMM 列表入口使用的渲染目标信息。
// Return the render-target information used by the CMM list entry point.
bool GetDcompTargetEntry(DcompTargetEntry* entry) noexcept;
// 在 Crimson Route surface 绘制期间发布当前 D2D 目标和 DWrite 工厂。
// Publish the current D2D target and DWrite factory while the Crimson Route surface is drawing.
void PublishDcompTarget(ID2D1RenderTarget* target, IDWriteFactory* writeFactory,
                        HWND hostWindow, std::uint64_t generation) noexcept;
// 撤销当前绘制目标的发布状态。
// Retract the published state of the current draw target.
void ClearDcompTarget() noexcept;

} // namespace cmm::cr_output
