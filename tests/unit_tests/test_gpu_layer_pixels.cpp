#include "rendering/cmm_gpu_draw.h"
#include "overlay/cmm_system_fonts.h"

#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#define CMM_EXPECT_LAYER(condition) do { \
    if (!(condition)) { \
        std::fprintf(stderr, "Assertion failed: %s (%s:%d)\n", #condition, __FILE__, __LINE__); \
        return 1; \
    } \
} while (0)

namespace {

using Microsoft::WRL::ComPtr;
using cmm::rendering::GpuDraw11;
using cmm::rendering::GpuDrawBatch;

struct WarpTarget {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11DeviceContext> deferred;
    ComPtr<ID3D11Texture2D> image;
    ComPtr<ID3D11Texture2D> staging;
    ComPtr<ID3D11RenderTargetView> rtv;
    GpuDraw11 renderer;

    bool Initialize(unsigned width, unsigned height) {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) return false;
        if (FAILED(device->CreateDeferredContext(0, &deferred))) return false;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &image)) ||
            FAILED(device->CreateRenderTargetView(image.Get(), nullptr, &rtv))) return false;
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &staging))) return false;
        return renderer.Initialize(device.Get());
    }

    bool Render(const GpuDrawBatch& batch, std::vector<std::uint8_t>& pixels, bool useDeferred = false) {
        const float clear[4]{};
        auto* drawContext = useDeferred ? deferred.Get() : context.Get();
        drawContext->ClearRenderTargetView(rtv.Get(), clear);
        if (!renderer.Record(drawContext, rtv.Get(), 64, 64, batch)) return false;
        if (useDeferred) {
            drawContext->OMSetRenderTargets(0, nullptr, nullptr);
            ComPtr<ID3D11CommandList> commands;
            if (FAILED(deferred->FinishCommandList(FALSE, &commands))) return false;
            context->ExecuteCommandList(commands.Get(), TRUE);
        }
        context->CopyResource(staging.Get(), image.Get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
        pixels.resize(64u * 64u * 4u);
        const auto* source = static_cast<const std::uint8_t*>(mapped.pData);
        for (unsigned y = 0; y < 64; ++y)
            std::memcpy(pixels.data() + size_t(y) * 64u * 4u, source + size_t(y) * mapped.RowPitch, 64u * 4u);
        context->Unmap(staging.Get(), 0);
        return true;
    }
};

void SetLayer(CrimsonDrawCommand& command, CrimsonDrawPaint& paint, CrimsonLayerEffect& layer,
              float left, float top, float right, float bottom, float opacity) {
    layer = {};
    layer.struct_size = sizeof(layer);
    layer.left = left;
    layer.top = top;
    layer.right = right;
    layer.bottom = bottom;
    layer.opacity = opacity;
    paint = {};
    paint.struct_size = sizeof(paint);
    paint.blend_mode = CRIMSON_BLEND_NORMAL;
    paint.layer = &layer;
    command = {};
    command.kind = CRIMSON_DRAW_LAYER_BEGIN;
    command.left = left;
    command.top = top;
    command.right = right;
    command.bottom = bottom;
    command.paint = &paint;
}

CrimsonDrawCommand Fill(float left, float top, float right, float bottom, CrimsonColorRGBA color) {
    CrimsonDrawCommand command{};
    command.kind = CRIMSON_DRAW_FILL_RECT;
    command.left = left;
    command.top = top;
    command.right = right;
    command.bottom = bottom;
    command.color = color;
    return command;
}

const std::uint8_t* Pixel(const std::vector<std::uint8_t>& pixels, unsigned x, unsigned y) {
    return pixels.data() + (size_t(y) * 64u + x) * 4u;
}

}

int TestGpuLayerPixels() {
    WarpTarget target;
    if (!target.Initialize(64, 64)) {
        std::printf("[SKIP] TestGpuLayerPixels requires a D3D11 WARP device\n");
        return 0;
    }
    const CrimsonColorRGBA white{255, 255, 255, 255};
    if (auto font = cmm::OpenInstalledFont(L"Segoe UI")) {
        CrimsonDrawCommand commands[2]{};
        commands[0] = Fill(4, 4, 31, 40, white);
        commands[0].kind = CRIMSON_DRAW_TEXT_UTF8;
        commands[0].utf8 = "M";
        const std::uint8_t green[]{0, 255, 0, 255};
        commands[1] = Fill(35, 8, 54, 29, white);
        commands[1].kind = CRIMSON_DRAW_BGRA;
        commands[1].pixels = green;
        commands[1].pixel_width = commands[1].pixel_height = 1;
        commands[1].stride = commands[1].byte_count = sizeof(green);

        for (const bool deferred : {false, true}) {
            GpuDrawBatch batch;
            std::vector<std::uint8_t> first, incremental, fresh;
            batch.Begin(font.get());
            commands[0].utf8 = "M";
            CMM_EXPECT_LAYER(batch.Append(commands, 2));
            CMM_EXPECT_LAYER(target.Render(batch, first, deferred));
            const auto shelf = batch.GlyphShelfStart();
            const auto generation = batch.GlyphGeneration();
            CMM_EXPECT_LAYER(Pixel(first, 44, 15)[1] == 255);

            // 新字形与上一个字形共用一行，目标图集仍由同一个绘制器持有。
            // The new glyph shares a shelf with the previous glyph in the same renderer's atlas.
            batch.Begin(font.get());
            commands[0].utf8 = "I";
            CMM_EXPECT_LAYER(batch.Append(commands, 2));
            CMM_EXPECT_LAYER(batch.GlyphShelfStart() == shelf && batch.GlyphGeneration() == generation);
            CMM_EXPECT_LAYER(target.Render(batch, incremental, deferred));

            GpuDrawBatch reference;
            reference.Begin(font.get());
            CMM_EXPECT_LAYER(reference.Append(commands, 2));
            CMM_EXPECT_LAYER(target.Render(reference, fresh, deferred));
            CMM_EXPECT_LAYER(first != fresh && incremental == fresh);
        }
    }
    {
        const std::uint8_t red[]{0, 0, 255, 255};
        const std::uint8_t green[]{0, 255, 0, 255};
        const cmm::rendering::Rect source{0, 0, 1, 1};
        GpuDrawBatch first, second;
        first.Begin(nullptr);
        second.Begin(nullptr);
        CMM_EXPECT_LAYER(first.AddUiBitmap(1, red, 1, 1, sizeof(red), 1));
        CMM_EXPECT_LAYER(second.AddUiBitmap(1, green, 1, 1, sizeof(green), 1));
        CMM_EXPECT_LAYER(first.UiRevision() == second.UiRevision());
        CMM_EXPECT_LAYER(first.UiQuad(1, 0, 0, 32, 32, source, white, {}));
        CMM_EXPECT_LAYER(second.UiQuad(1, 0, 0, 32, 32, source, white, {}));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT_LAYER(target.Render(first, pixels) && Pixel(pixels, 16, 16)[2] == 255);
        CMM_EXPECT_LAYER(target.Render(second, pixels) && Pixel(pixels, 16, 16)[1] == 255);
        CMM_EXPECT_LAYER(target.Render(first, pixels) && Pixel(pixels, 16, 16)[2] == 255);
    }
    {
        GpuDrawBatch indexedBatch;
        indexedBatch.Begin(nullptr);
        CrimsonDrawCommand indexedCommands[2]{};
        CrimsonDrawPaint additivePaint{};
        additivePaint.struct_size = sizeof(additivePaint);
        additivePaint.blend_mode = CRIMSON_BLEND_ADD;
        indexedCommands[0] = Fill(4, 4, 16, 16, white);
        indexedCommands[1] = Fill(32, 32, 48, 48, white);
        indexedCommands[1].paint = &additivePaint;
        CMM_EXPECT_LAYER(indexedBatch.Append(indexedCommands, 2));
        std::vector<std::uint8_t> indexedPixels;
        CMM_EXPECT_LAYER(target.Render(indexedBatch, indexedPixels));
        CMM_EXPECT_LAYER(Pixel(indexedPixels, 40, 40)[3] > 240);
        CMM_EXPECT_LAYER(target.Render(indexedBatch, indexedPixels, true));
        CMM_EXPECT_LAYER(Pixel(indexedPixels, 40, 40)[3] > 240);
    }
    {
        // 放大单个纹素，四边都不能混入相邻的蓝色或空白。
        // A magnified texel must stay red on all four edges next to blue and empty atlas space.
        GpuDrawBatch tiles;
        tiles.Begin(nullptr);
        const std::uint8_t blue[]{255, 0, 0, 255};
        const std::uint8_t red[]{0, 0, 255, 255};
        CMM_EXPECT_LAYER(tiles.AddUiBitmap(1, blue, 1, 1, 4, 1));
        CMM_EXPECT_LAYER(tiles.AddUiBitmap(2, red, 1, 1, 4, 1));
        CMM_EXPECT_LAYER(tiles.AddUiBitmap(3, blue, 1, 1, 4, 1));
        CMM_EXPECT_LAYER(tiles.UiQuad(2, 0, 0, 32, 64, {0, 0, 1, 1}, white, {0, 0, 64, 64}));
        CMM_EXPECT_LAYER(tiles.UiQuadCorners(2, {64, 0}, {64, 64}, {32, 64}, {32, 0},
                                           {0, 0, 1, 1}, white, {0, 0, 64, 64}));
        std::vector<std::uint8_t> pixels;
        CMM_EXPECT_LAYER(target.Render(tiles, pixels));
        for (unsigned y = 0; y < 64; ++y)
            for (unsigned x = 0; x < 64; ++x)
                CMM_EXPECT_LAYER(std::memcmp(Pixel(pixels, x, y), red, 4) == 0);
    }
    GpuDrawBatch batch;
    batch.Begin(nullptr);

    CrimsonDrawCommand commands[8]{};
    CrimsonDrawPaint outerPaint{}, innerPaint{};
    CrimsonLayerEffect outerLayer{}, innerLayer{};
    SetLayer(commands[0], outerPaint, outerLayer, 4, 4, 60, 60, 0.5f);
    commands[1] = Fill(8, 8, 18, 48, white);
    SetLayer(commands[2], innerPaint, innerLayer, 20, 20, 40, 40, 0.5f);
    commands[3] = Fill(20, 20, 40, 40, white);
    commands[4].kind = CRIMSON_DRAW_LAYER_END;
    commands[5] = Fill(48, 8, 56, 48, white);
    commands[6].kind = CRIMSON_DRAW_LAYER_END;
    CMM_EXPECT_LAYER(batch.Append(commands, 7));
    CMM_EXPECT_LAYER(batch.LayerOperations().size() == 4);
    CMM_EXPECT_LAYER(batch.LayerOperations()[0].endOperationIndex == 3);
    CMM_EXPECT_LAYER(batch.LayerOperations()[1].endInstanceIndex == 2);

    std::vector<std::uint8_t> pixels;
    CMM_EXPECT_LAYER(target.Render(batch, pixels));
    const auto* outerOnly = Pixel(pixels, 12, 12);
    const auto* nested = Pixel(pixels, 28, 28);
    const auto* outerRight = Pixel(pixels, 52, 12);
    CMM_EXPECT_LAYER(outerOnly[3] >= 124 && outerOnly[3] <= 132);
    CMM_EXPECT_LAYER(nested[3] >= 60 && nested[3] <= 68);
    CMM_EXPECT_LAYER(outerRight[3] >= 124 && outerRight[3] <= 132);
    CMM_EXPECT_LAYER(target.Render(batch, pixels, true));
    outerOnly = Pixel(pixels, 12, 12);
    nested = Pixel(pixels, 28, 28);
    outerRight = Pixel(pixels, 52, 12);
    CMM_EXPECT_LAYER(outerOnly[3] >= 124 && outerOnly[3] <= 132);
    CMM_EXPECT_LAYER(nested[3] >= 60 && nested[3] <= 68);
    CMM_EXPECT_LAYER(outerRight[3] >= 124 && outerRight[3] <= 132);
    return 0;
}
