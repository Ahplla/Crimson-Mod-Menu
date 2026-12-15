#pragma once

#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

// 本文件：紧凑性能叠加层声明 —— 常驻屏幕左上角的小型性能读数面板，由诊断页开关启停
// This file: declares the compact performance overlay — a small always-on performance readout pinned to the top left,
// switched from the diagnostics page

namespace cmm::ui {

// 是否启用：渲染门控与绘制共用同一份原子快照，关闭时不绘制也不采样
// Whether it is enabled: the render gate and the drawing share one atomic snapshot, so a disabled overlay neither draws
// nor samples
bool CompactPerformanceOverlayEnabled() noexcept;

// 绘制紧凑性能叠加层：使用叠加层自己的 D2D 目标与 DirectWrite 工厂，按设备像素绘制在左上角
// Draw the compact performance overlay with the overlay's own D2D target and DirectWrite factory, anchored to the top
// left corner in device pixels
void RenderCompactPerformanceOverlay(ID2D1RenderTarget* dc, IDWriteFactory* dwrite, float screenWidth, float screenHeight);

// 释放缓存资源：叠加层停止或渲染目标销毁前调用，避免继续持有已释放的 D2D 对象
// Release cached resources before the overlay stops or a render target is destroyed, so no released D2D object is kept
void ReleaseCompactPerformanceOverlayResources() noexcept;

// 结束 cmm::ui 命名空间。
// End the cmm::ui namespace.
}
