#pragma once

#include "rendering/cmm_gpu_draw.h"

#include <cstdint>
#include <string>
#include <vector>

// 本文件：无设备的参考光栅器声明 —— 直接把 GpuDrawBatch 的实例列表画进预乘 BGRA 缓冲，
// 不需要 D3D 设备、交换链或任何 GPU 资源，因此可以逐像素比较改动前后的宿主绘制结果。
// This file: declares the device-less reference rasterizer — it draws a GpuDrawBatch's instance list
// straight into a premultiplied BGRA buffer with no D3D device, swap chain or GPU resource at all, so a
// host frame can be compared pixel by pixel before and after a change.

namespace cmm::test {

// 参考光栅器：只保存像素缓冲，实例数据、字形图集与界面图集都从批次读取。
// The reference rasterizer holds only a pixel buffer; instance data, the glyph atlas and the UI atlas all
// come from the batch.
class HeadlessTarget {
public:
    // 按目标尺寸重建缓冲并清零为全透明。
    // Resize the buffer to the target size and clear it to fully transparent.
    void Resize(unsigned width, unsigned height);

    // 用预乘 BGRA 清屏；与生产路径的 ClearRenderTargetView 等价。
    // Clear with a premultiplied BGRA value, equivalent to the production ClearRenderTargetView.
    void Clear(std::uint8_t b, std::uint8_t g, std::uint8_t r, std::uint8_t a);

    // 按实例顺序绘制整批；sdrWhiteNits 与 GpuDraw11::Record 的同名参数一致，0 表示不做 HDR 白点映射。
    // Draw the whole batch in instance order; sdrWhiteNits matches GpuDraw11::Record, and 0 skips the HDR
    // white-point mapping.
    bool Draw(const rendering::GpuDrawBatch& batch, float sdrWhiteNits = 0.0f);

    unsigned Width() const noexcept { return width_; }
    unsigned Height() const noexcept { return height_; }

    // 像素缓冲：预乘 BGRA，行距为 width*4。
    // The pixel buffer: premultiplied BGRA with a row pitch of width*4.
    const std::vector<std::uint8_t>& Pixels() const noexcept { return pixels_; }

    // 读取一个像素；越界返回假。
    // Read one pixel; out-of-range coordinates return false.
    bool Sample(unsigned x, unsigned y, std::uint8_t out[4]) const;

private:
    unsigned width_ = 0;
    unsigned height_ = 0;
    std::vector<std::uint8_t> pixels_;
};

// 把预乘 BGRA 缓冲写成 8 位 RGBA PNG（stored-deflate，无压缩，便于直接打开查看）。
// premultiplied 为真时原样写出预乘值；为假时先反预乘，得到浏览器与看图软件按直通 alpha 解释的图像。
// Write a premultiplied BGRA buffer as an 8-bit RGBA PNG using stored-deflate blocks, so it opens directly
// in any viewer. A true premultiplied writes the values untouched; false un-premultiplies first, matching how
// viewers interpret straight alpha.
bool WritePng(const char* path, const std::uint8_t* bgra, unsigned width, unsigned height,
              bool premultiplied = false);

} // namespace cmm::test
