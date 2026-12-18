#pragma once

#include "rendering/cmm_gpu_draw.h"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// 本文件：无设备的参考光栅器声明 —— 直接把 GpuDrawBatch 的实例列表画进预乘 BGRA 缓冲，
// 不需要 D3D 设备、交换链或任何 GPU 资源，因此可以逐像素比较改动前后的宿主绘制结果。
// 图层解析路径（暂存区域、两遍可分离模糊、投影、颜色矩阵与着色、按层不透明度合成）也在本文件内复刻。
// This file: declares the device-less reference rasterizer — it draws a GpuDrawBatch's instance list
// straight into a premultiplied BGRA buffer with no D3D device, swap chain or GPU resource at all, so a
// host frame can be compared pixel by pixel before and after a change. The layer resolution path (scratch
// region, two-pass separable blur, drop shadow, colour matrix and tint, and composition at the layer's
// opacity) is mirrored here too.

namespace cmm::test {

// 滤镜采样边缘规则：自有内容用镜像（模糊不会把边缘压暗），游戏画面源用夹取（画面之外没有内容）。
// Filter sampling edge rule: mirrored for the layer's own content so a blur never darkens an edge, and
// clamped for the game frame because there is nothing beyond the frame.
enum class EdgeRule { Mirror, Clamp };

// 一个层滤镜：模糊、投影、颜色矩阵、着色与噪点是五种实现，编号与宿主的 CrimsonLayerFilterKind 一致；
// 半径、偏移、颜色与噪点参数都是像素或直通 alpha 值。
// One layer filter: blur, drop shadow, colour matrix, tint and noise are the five implementations, numbered like
// the host's CrimsonLayerFilterKind; the radius, offset, colour and noise parameters are in pixels or straight
// alpha.
struct LayerFilter {
    enum class Kind : std::uint32_t { Blur = 0, Shadow, ColorMatrix, Tint, Noise };
    Kind kind = Kind::Blur;
    float radius = 0.f;   // 模糊半径与投影模糊半径，像素
                          // Blur radius and shadow blur radius, in pixels
    float offset[2]{};    // 投影偏移，像素
                          // Shadow offset, in pixels
    float color[4]{};     // 投影颜色（0 到 1 直通 alpha）或着色颜色（0 到 255 分量，使用时除以 255 归一化，
                          // 与宿主 CrimsonColorRGBA 同口径）
                          // Shadow colour (0 to 1 straight alpha) or tint colour (0 to 255 components,
                          // normalized by 255 at use, the same rule as the host's CrimsonColorRGBA)
    float matrix[20]{};   // 5x4 颜色矩阵（5 行 4 列），行主序：前四行是 R/G/B/A 输出通道对 (R,G,B,A)
                          // 输入的系数，最后一行（下标 16 到 19）是加性偏移
                          // 5x4 colour matrix (5 rows, 4 columns), row major: the first four rows hold the
                          // R/G/B/A output coefficients over (R,G,B,A) inputs, the last row (indices 16 to 19)
                          // is the additive offset
    float matrix_amount = 1.f; // 颜色矩阵混合比，0 到 1，在原色与矩阵变换色之间混合
                               // Colour matrix blend, 0 to 1, mixing the original and the matrix-transformed
                               // colour
    float amount = 0.f;   // 噪点强度，0 到 1；着色滤镜的混合强度也由它控制
                          // Noise strength, 0 to 1; also the blend strength of the tint filter
    std::uint32_t seed = 0; // 噪点种子，同一种子同一像素结果一致
                          // Noise seed; the same seed at the same pixel always yields the same value
};

// 一层合成描述：内容取批次实例列表里的一段，范围与裁剪决定有效区域，滤镜链决定这一层怎么被处理。
// A layer description: the content is one stretch of the batch's instance list, the bounds and the clip decide
// the effective region, and the filter chain decides how the layer is processed.
struct LayerSpec {
    // 内容区间：批次实例列表里的 [first, first + count)。空区间表示这一层只有游戏画面。
    // Content range: [first, first + count) of the batch's instance list. An empty range means the layer holds
    // only the game frame.
    unsigned first = 0;
    unsigned count = 0;
    // 逻辑范围与裁剪框；clip 的右边不大于左边表示不裁剪。
    // The logical bounds and the clip box; a clip whose right edge does not exceed its left edge means no clip.
    rendering::Rect bounds{};
    rendering::Rect clip{};
    float opacity = 1.f;      // 层不透明度
                              // Layer opacity
    LayerFilter filters[3]{};  // 滤镜链，最多三步，与宿主的上限一致
                              // The filter chain, at most three steps like the host's cap
    unsigned filterCount = 0;
    bool includeGameFrame = false;  // 是否把合成游戏画面并入本层
                                    // Whether the synthetic game frame joins this layer
};

// 参考光栅器：只保存像素缓冲，实例数据、字形图集与界面图集都从批次读取。
// The reference rasterizer holds only a pixel buffer; instance data, the glyph atlas and the UI atlas all
// come from the batch.
class HeadlessTarget {
public:
    // 一块预乘 BGRA 画布：originX/originY 是画布左上角在设备坐标里的位置，
    // 暂存区域因此可以只覆盖有效区域，而不必铺满整个设备。
    // One premultiplied BGRA canvas: originX/originY place its top left corner in device coordinates, so a
    // scratch region covers only the effective area instead of the whole device.
    struct Canvas {
        std::vector<std::uint8_t> pixels;
        unsigned width = 0;
        unsigned height = 0;
        float originX = 0.0f;
        float originY = 0.0f;
    };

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

    // 带层描述的绘制：layers 按顺序覆盖批次实例列表的连续区间，区间之外的实例直接画进目标。
    // gameFrame 为合成的游戏画面，声明 includeGameFrame 的层会以它为底并按夹取规则处理边缘；
    // 没有提供 gameFrame 时该层被拒绝，按回退画法原样画在目标上，与宿主的能力检查一致。
    // Draw with layer descriptions: layers cover consecutive stretches of the batch's instance list and
    // instances outside those stretches draw straight into the target. The gameFrame stands in for the game
    // frame; a layer declaring includeGameFrame starts from it and clamps at its edges. Without a gameFrame
    // that layer is rejected and draws unfiltered onto the target, matching the host's capability check.
    bool Draw(const rendering::GpuDrawBatch& batch, const std::vector<LayerSpec>& layers,
              const HeadlessTarget* gameFrame, float sdrWhiteNits = 0.0f);

    // 解释批次自带的离屏操作（kind 21/22/23）：命名表面按名称持有、跨调用复用（与 GPU 后端的跨帧持久
    // 同语义），OFFSCREEN_BEGIN/END 之间的内容渲染进命名表面，SURFACE_REGION 把命名表面采样成位图画进
    // 当前目标。采样 UV 的折算与清屏色的写入都与两个 GPU 后端逐字节一致。只读的 "@background" 采样游戏
    // 帧副本——无头环境没有真实游戏画面，这里改为采样一张与目标同尺寸的纯色占位画布（不透明中灰），
    // 折算口径与 GPU 后端按副本尺寸折算一致。图层操作（kind 19/20）不在这里
    // 解释——其内容按退化口径原样画进当前目标并计数进 RejectedLayers，混用图层与离屏表面的批次请改用
    // LayerSpec 重载描述图层。
    // Interprets the batch's own offscreen operations (kinds 21/22/23): named surfaces are held by name and
    // reused across calls (the same cross-frame persistence semantics as the GPU backends), content between
    // OFFSCREEN_BEGIN/END renders into the named surface, and SURFACE_REGION samples a named surface into the
    // current target as a bitmap. The sampling-UV fixup and the clear-color write are byte-identical to both
    // GPU backends. The read-only "@background" samples the game-frame copy — headless has no real game
    // frame, so it samples a solid-color placeholder canvas the size of the target (opaque mid gray) instead,
    // with the same fixup rule as the GPU backends computing UVs from the copy size. Layer operations
    // (kinds 19/20) are not interpreted here — their content draws into the
    // current target under the degrade rule and counts toward RejectedLayers; for a batch mixing layers and
    // offscreen surfaces, describe the layers through the LayerSpec overload instead.
    bool DrawWithSurfaces(const rendering::GpuDrawBatch& batch, float sdrWhiteNits = 0.0f);

    unsigned Width() const noexcept { return width_; }
    unsigned Height() const noexcept { return height_; }

    // 像素缓冲：预乘 BGRA，行距为 width*4。
    // The pixel buffer: premultiplied BGRA with a row pitch of width*4.
    const std::vector<std::uint8_t>& Pixels() const noexcept { return pixels_; }

    // 无法复刻而被跳过的实例数：本光栅器只认识 kind 0 至 kind 8，新增类型宁可整条跳过也不猜。
    // 有实例被跳过时，把图像当作基准之前必须先补上对应的着色器分支。
    // Number of instances skipped because they cannot be reproduced: this rasterizer only knows kinds 0 to 8,
    // and a new kind is skipped instead of guessed. When this is nonzero, the shader branch must be added
    // before the image is trusted as a baseline.
    unsigned SkippedInstances() const noexcept { return skippedInstances_; }

    // 被拒绝的层数（声明了游戏画面却没有可用画面，或本帧层面积超过一屏等效）。
    // 被拒绝的层不做滤镜，直接画在目标上。
    // Layers rejected this frame, either because the game frame was declared without a usable copy or because
    // the frame's layer area exceeded one full-screen equivalent. A rejected layer draws unfiltered onto the
    // target.
    unsigned RejectedLayers() const noexcept { return rejectedLayers_; }

    // 被跳过的表面区域数（DrawWithSurfaces 里采样源完全在表面之外、或采样正被渲染的表面）。
    // Surface regions skipped by DrawWithSurfaces, either because the sampling source lay entirely outside the
    // surface or because it sampled the surface currently being rendered.
    unsigned SkippedRegions() const noexcept { return skippedRegions_; }

    // 读取一个像素；越界返回假。
    // Read one pixel; out-of-range coordinates return false.
    bool Sample(unsigned x, unsigned y, std::uint8_t out[4]) const;

private:
    void ResetCanvas(Canvas& canvas, unsigned width, unsigned height, float originX, float originY);

    unsigned width_ = 0;
    unsigned height_ = 0;
    unsigned skippedInstances_ = 0;
    unsigned rejectedLayers_ = 0;
    unsigned skippedRegions_ = 0;
    std::vector<std::uint8_t> pixels_;
    // 命名离屏表面：按名称持有、跨 DrawWithSurfaces 调用复用，尺寸变化时重建（内容随之失效），
    // 与 GPU 后端的表面生命周期同口径。
    // Named offscreen surfaces: held by name and reused across DrawWithSurfaces calls, rebuilt on a size
    // change (content invalidated with it), the same lifecycle rule as the GPU backends.
    std::unordered_map<std::string, Canvas> surfaces_;
};

// 把预乘 BGRA 缓冲写成 8 位 RGBA PNG（stored-deflate，无压缩，便于直接打开查看）。
// premultiplied 为真时原样写出预乘值；为假时先反预乘，得到浏览器与看图软件按直通 alpha 解释的图像。
// Write a premultiplied BGRA buffer as an 8-bit RGBA PNG using stored-deflate blocks, so it opens directly
// in any viewer. A true premultiplied writes the values untouched; false un-premultiplies first, matching how
// viewers interpret straight alpha.
bool WritePng(const char* path, const std::uint8_t* bgra, unsigned width, unsigned height,
              bool premultiplied = false);

} // namespace cmm::test
