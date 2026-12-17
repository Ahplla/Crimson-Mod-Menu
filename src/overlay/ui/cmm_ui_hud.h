#pragma once

#include <windows.h>
#include "crimson_mod_menu_api.h"
#include "rendering/cmm_native_text.h"

// 本文件：紧凑性能叠加层声明 —— 常驻屏幕左上角的小型性能读数面板，由诊断页开关启停
// This file: declares the compact performance overlay — a small always-on performance readout pinned to the top left,
// switched from the diagnostics page

namespace cmm::ui {

// 是否启用：渲染门控与绘制共用同一份原子快照，关闭时不绘制也不采样
// Whether it is enabled: the render gate and the drawing share one atomic snapshot, so a disabled overlay neither draws
// nor samples
bool CompactPerformanceOverlayEnabled() noexcept;
// 首选当前游戏语言字体，游戏字体不可用时才读取系统字体。
// Prefer the current game's language font. Read installed fonts only if no game font is available.
rendering::NativeFont* GetCompactHudFont();

// 使用统一绘制命令提交性能面板。
// Submit the performance panel through the shared drawing commands.
void RenderCompactPerformanceOverlay(const CrimsonModMenuApiV1& api, float screenWidth, float screenHeight,
                                     rendering::NativeFont* measurementFont = nullptr);

void ReleaseCompactPerformanceOverlayResources() noexcept;

// 结束 cmm::ui 命名空间。
// End the cmm::ui namespace.
}
