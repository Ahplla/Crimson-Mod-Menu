#pragma once

#include <cstdint>
#include <vector>

// 本文件：界面纹理像素缓冲声明 —— 只保留直通 alpha 的 BGRA 数据，解码与合成由调用方完成
// This file: the UI texture pixel buffer — only the straight-alpha BGRA data, with decoding and composition
// left to the caller

namespace cmm::ui {

// [GameCSS] templatecommon.css:1535,1538 与 cdcommon.css:75 的 multiply 同时保留源 RGB 和 alpha。
// [GameCSS] templatecommon.css:1535,1538 and cdcommon.css:75 multiply preserves both source RGB and alpha.
struct UiTexturePixels {
    unsigned width = 0;
    unsigned height = 0;
    std::vector<std::uint8_t> bgra;
};

} // namespace cmm::ui
