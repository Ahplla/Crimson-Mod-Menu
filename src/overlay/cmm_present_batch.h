#pragma once

// 直接包含 Crimson Route 的同一套 GPU 批次实现，以保留其配色与自适应绘制行为。
// Directly include the same Crimson Route GPU batch implementation to retain its palette and adaptive drawing behavior.
#include "rendering/crimson_route_gpu_batch.h"

namespace cmm::cr_output {

// 暴露 Crimson Route 的颜色变换结构，供 CMM 交换链生命周期传递颜色状态。
// Expose the Crimson Route color transform structure for CMM swap-chain lifecycle color state.
using OutputColorTransform = crimson_route_gpu_batch::OutputColorTransform;

// 暴露 Crimson Route 的屏幕仿射变换，供后续菜单图层直接复用。
// Expose the Crimson Route screen affine transform for direct reuse by later menu layers.
using ScreenAffineTransform = crimson_route_gpu_batch::ScreenAffineTransform;

// 描述 CMM 生成的预乘 BGRA 层；像素只在本帧由调用方持有。
// Describe a premultiplied BGRA layer produced by CMM; the caller owns the pixels only for this frame.
struct FullscreenLayer {
    // CPU 像素指针。
    // CPU pixel pointer.
    const std::uint8_t* pixels = nullptr;
    // 有效宽度。
    // Valid width.
    std::uint32_t width = 0;
    // 有效高度。
    // Valid height.
    std::uint32_t height = 0;
    // 源行距。
    // Source row pitch.
    std::uint32_t stride = 0;
    // 内容修订号。
    // Content revision.
    std::uint64_t revision = 0;
};

} // namespace cmm::cr_output
