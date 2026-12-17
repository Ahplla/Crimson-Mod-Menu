#pragma once
#include "../../core/cmm_background_task.h"
#include "rendering/cmm_gfx.h"
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

namespace cmm::ui {
struct FontPreviewRequest {
    std::wstring family;
    std::wstring sample;
    std::string language;
    bool allowGameFont = false;
    uint64_t revision = 0;
    float width = 0, height = 0;
    float scaleX = 1, scaleY = 1;
    float phaseX = 0, phaseY = 0;
    bool operator==(const FontPreviewRequest&) const = default;
};

struct FontPreviewPixels {
    UINT width = 0, height = 0;
    float offsetX = 0, offsetY = 0;
    std::vector<BYTE> pixels;
};

// 任务只传递独立请求和像素；渲染目标及位图始终由界面线程管理。
// Tasks exchange independent requests and pixels only; render targets and bitmaps stay on the UI thread.
struct FontPreviewState {
    FontPreviewRequest request;
    BackgroundTask<FontPreviewPixels> task;
    Microsoft::WRL::ComPtr<gfx::Bitmap> bitmap;
    gfx::Surface* target = nullptr;
    bool uploadAttempted = false;
};

void DrawFontPreview(FontPreviewState& state, gfx::Surface* dc,
                     FontPreviewRequest request, const gfx::Rect& bounds, bool frozen);

#ifdef CMM_UNIT_TESTS
// 替换耗时后端以验证阻塞与过期结果；生产路径完整执行字体解析和光栅化。
// Replace the costly backend to test blocking and stale results; production resolves and rasterizes the font fully.
void SetFontPreviewRendererForTests(FontPreviewPixels (*render)(const FontPreviewRequest&));
#endif
}
