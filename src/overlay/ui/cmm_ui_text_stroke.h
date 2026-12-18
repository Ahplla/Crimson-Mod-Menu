#pragma once

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace cmm::ui {

// [GameCSS] templatecommon.css:366 .interaction-keyguide-text 描边为 1px；[GameDXIL] font.dxil.txt:747-825 取屏幕像素九邻域最大覆盖率。
// [GameCSS] templatecommon.css:366 .interaction-keyguide-text uses a 1px stroke; [GameDXIL] font.dxil.txt:747-825 takes the maximum coverage over nine screen-pixel neighbors.
// UV 导数给出一屏幕像素的偏移；输入已栅格化为目标像素，因此这里不再按 UI 缩放放大半径。
// UV derivatives provide one screen-pixel offsets; the input is already rasterized at target resolution, so UI scaling does not enlarge this radius again.
// radius 为设备像素膨胀半径：1 还原九邻域口径（上述游戏原生描边），更大的值取 (2r+1)² 方窗最大覆盖率，
// 供 CrimsonDrawTextParams.stroke_width 按设备像素换算后的半径驱动；调用方保证 radius >= 1。
// radius is the dilation radius in device pixels: 1 restores the nine-neighbour rule (the game-native stroke
// above), larger values take the maximum coverage over a (2r+1)^2 square window, driven by the radius that
// CrimsonDrawTextParams.stroke_width converts to in device pixels; callers guarantee radius >= 1.
inline bool DilateGameTextStrokeCoverage(std::span<const uint8_t> coverage,
                                         uint32_t width, uint32_t height,
                                         std::vector<uint8_t>& dilated,
                                         uint32_t radius = 1) {
    dilated.clear();
    const size_t count = static_cast<size_t>(width) * height;
    if (width == 0 || height == 0 || coverage.size() != count || radius == 0) return false;
    dilated.resize(count);
    for (uint32_t y = 0; y < height; ++y) {
        const uint32_t y0 = y > radius ? y - radius : 0;
        const uint32_t y1 = std::min(y + radius, height - 1);
        for (uint32_t x = 0; x < width; ++x) {
            const uint32_t x0 = x > radius ? x - radius : 0;
            const uint32_t x1 = std::min(x + radius, width - 1);
            uint8_t value = 0;
            for (uint32_t yy = y0; yy <= y1; ++yy)
                for (uint32_t xx = x0; xx <= x1; ++xx)
                    value = std::max(value, coverage[static_cast<size_t>(yy) * width + xx]);
            dilated[static_cast<size_t>(y) * width + x] = value;
        }
    }
    return true;
}

}
