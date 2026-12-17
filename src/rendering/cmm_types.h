#pragma once

#include <algorithm>

// 本文件：渲染层共用的几何与颜色值类型 —— 不依赖任何图形 API，供排版、绘制命令与测试共用
// This file: geometry and color value types shared by the render layer — free of any graphics API so
// layout, draw commands and tests share them.

namespace cmm::rendering {

struct Rect {
    float left = 0.0f;
    float top = 0.0f;
    float right = 0.0f;
    float bottom = 0.0f;

    float Width() const noexcept { return right - left; }
    float Height() const noexcept { return bottom - top; }
    bool Empty() const noexcept { return right <= left || bottom <= top; }
    bool operator==(const Rect&) const = default;
};

struct Point {
    float x = 0.0f;
    float y = 0.0f;
    bool operator==(const Point&) const = default;
};

// 非预乘线性颜色；a 为不透明度。
// Non-premultiplied linear color; a is opacity.
struct Color {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
    bool operator==(const Color&) const = default;
};

// 二维仿射变换，列主序，等价于常见的 (m11 m12 / m21 m22 / dx dy) 排布。
// Two-dimensional affine transform in column-major order, matching the usual (m11 m12 / m21 m22 / dx dy) layout.
struct Matrix {
    float m11 = 1.0f, m12 = 0.0f;
    float m21 = 0.0f, m22 = 1.0f;
    float dx = 0.0f, dy = 0.0f;

    // 单位矩阵判断；静态构造见 Identity()。
    // Unit-matrix test; the factory is Identity().
    bool IsIdentity() const noexcept {
        return m11 == 1.0f && m12 == 0.0f && m21 == 0.0f && m22 == 1.0f && dx == 0.0f && dy == 0.0f;
    }

    Point Apply(float x, float y) const noexcept {
        return {x * m11 + y * m21 + dx, x * m12 + y * m22 + dy};
    }

    Matrix operator*(const Matrix& value) const noexcept {
        Matrix result;
        result.m11 = m11 * value.m11 + m12 * value.m21;
        result.m12 = m11 * value.m12 + m12 * value.m22;
        result.m21 = m21 * value.m11 + m22 * value.m21;
        result.m22 = m21 * value.m12 + m22 * value.m22;
        result.dx = dx * value.m11 + dy * value.m21 + value.dx;
        result.dy = dx * value.m12 + dy * value.m22 + value.dy;
        return result;
    }

    // 单位矩阵：既有的绘制调用在每帧开始时用它复位变换。
    // The unit matrix; existing draw calls use it to reset the transform at the start of a frame.
    static Matrix Identity() noexcept { return Matrix{}; }

    static Matrix Translation(float x, float y) noexcept {
        Matrix result;
        result.dx = x;
        result.dy = y;
        return result;
    }

    static Matrix Scale(float x, float y) noexcept {
        Matrix result;
        result.m11 = x;
        result.m22 = y;
        return result;
    }
};

} // namespace cmm::rendering
