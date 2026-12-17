// 文件用途：单元测试的录制夹具 —— 把 gfx 绘制目标接到 GPU 批次上，并对齐系统字体栈
// File purpose: recording fixture for unit tests — attaches the gfx drawing target to a GPU batch and
// supplies a system font stack
#pragma once

#include "rendering/cmm_gfx.h"

#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <vector>

namespace cmm::test {

// 读取系统字体文件；缺失时返回空字节。测试只用系统字体，避免依赖游戏归档。
// Read a system font file, returning empty bytes when it is missing. Tests use system fonts only, so
// they never depend on the game archive.
inline std::vector<std::uint8_t> ReadSystemFont(const wchar_t* name) {
    std::vector<std::uint8_t> bytes;
    const std::filesystem::path path = std::filesystem::path(L"C:\\Windows\\Fonts") / name;
    FILE* file = nullptr;
    if (_wfopen_s(&file, path.c_str(), L"rb") != 0 || !file) return bytes;
    _fseeki64(file, 0, SEEK_END);
    const auto size = _ftelli64(file);
    _fseeki64(file, 0, SEEK_SET);
    if (size > 0 && size <= 64ll * 1024 * 1024) {
        bytes.resize(static_cast<std::size_t>(size));
        if (std::fread(bytes.data(), 1, bytes.size(), file) != bytes.size()) bytes.clear();
    }
    std::fclose(file);
    return bytes;
}

// 打开一个可用的拉丁字体；环境里没有系统字体时返回空，调用方据此跳过文字断言。
// Open one usable Latin font; returns null when the environment has no system font, so callers can
// skip text assertions.
inline std::shared_ptr<rendering::NativeFont> OpenLatinFont() {
    for (const wchar_t* name : {L"segoeui.ttf", L"arial.ttf", L"tahoma.ttf", L"consola.ttf"}) {
        auto bytes = ReadSystemFont(name);
        if (bytes.empty()) continue;
        if (auto* font = rendering::NativeFont::Open(std::move(bytes)).release())
            return std::shared_ptr<rendering::NativeFont>(font);
    }
    return {};
}

// 录制夹具：批次、字体栈与已接好的绘制目标。Begin() 清空实例但保留字形与界面图集，
// 与生产的逐帧节奏一致。
// The recording fixture: batch, font stack and attached drawing target. Begin() clears the instances
// while keeping the glyph and UI atlases, matching the production per-frame rhythm.
struct GfxRecord {
    rendering::GpuDrawBatch batch;
    rendering::FontStack fonts;
    gfx::Surface surface;
    std::shared_ptr<rendering::NativeFont> font = OpenLatinFont();
    unsigned width = 0;
    unsigned height = 0;

    // 按目标尺寸接线；有字体时同时绑进字体栈，供文字折算成字形实例。
    // Wire the fixture for the given target size; a discovered font joins the stack so text folds into
    // glyph instances.
    GfxRecord& Attach(unsigned targetWidth, unsigned targetHeight) {
        width = targetWidth;
        height = targetHeight;
        if (font) fonts.Add(font);
        batch.Begin(font.get());
        surface.Attach(&batch, &fonts, width, height);
        return *this;
    }

    // 开始新的一帧，实例清零而图集留存。
    // Start a new frame: instances reset while the atlases survive.
    void Begin() { batch.Begin(font.get()); }

    const std::vector<rendering::GpuDrawBatch::Instance>& Instances() const { return batch.Instances(); }
};

// 单条记录的边界与期望值比较；用同一容差，避免浮点折算造成假失败。
// Compare one recorded instance's edges against the expected value with a single tolerance, so
// float folding never fails a test spuriously.
inline bool Near(float left, float right, float tolerance = 0.01f) {
    return (left < right ? right - left : left - right) <= tolerance;
}

} // namespace cmm::test
