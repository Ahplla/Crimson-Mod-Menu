# Drawing API

Crimson Mod Menu provides drawing through the single CrimsonModMenuApiV1 function table. This guide covers the latest C++ SDK and the C command interface. The drawing commands use API version 1 and registration ABI version 1; both remain distinct from the product release.

## Contents

1. [Text](#drawing-text)
2. [Lines and curves](#drawing-lines-and-curves)
3. [Shapes and meshes](#drawing-shapes-and-meshes)
4. [Paths](#drawing-paths)
5. [Images and masks](#drawing-images-and-masks)
6. [State and layers](#drawing-state-and-layers)
7. [Paint, gradients, and blending](#drawing-paint-gradients-and-blending)
8. [Effects and surfaces](#drawing-effects-and-surfaces)
9. [Resources and submission](#drawing-resources-and-submission)

Latest C++ SDK and C API examples use API v1 and registration ABI v1 through the same CrimsonModMenuApiV1 table. The Legacy 1.1.0 C++ variant documents its actual text-only drawing surface: it has no DrawList or command submission API. Its old text call is shown only to detect the retired path; on current hosts it returns false and the requested non-text feature remains unavailable. Unsupported commands fail the complete new API batch.

## Versioned example format

Each operation group below shows the same task in the latest C++ SDK, Legacy 1.1.0 C++ SDK, and C API. All three use API version 1 and registration ABI version 1 through the same CrimsonModMenuApiV1 table. Initialize and validate that table once, register callbacks after successful negotiation, keep callback state alive until unregister completes, and save configuration through the selected persistence API.

## Drawing Text

Crimson Mod Menu text commands accept UTF-8 or wide strings. Text uses the current game language font stack when no custom family is selected. The string, style and any family name remain borrowed until Flush returns.

| Operation | Inputs | Result |
| --- | --- | --- |
| Text | Top left, bottom right, string, optional CrimsonDrawTextParams | Adds a clipped text command to the current batch. |
| MeasureText | String, optional style, maximum width and height | Returns measured width, height, baseline and line count when the host supports the query. |
| Editor | Existing editor handle, bounds and style | Draws an editor and routes edits through its registered callback. |

Set font size to a finite positive value. Use custom_font_family only when the mod needs a specific installed or game font family. Text bounds define the layout box; they do not transfer ownership of the string.

## Submission example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawLabel(const CrimsonModMenuApiV1& api, const char* value) {
    if (!value || !CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    list.Text({24.0f, 24.0f}, {360.0f, 56.0f}, value, &style);
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawLabel(const crimson::Client& client, void* legacyTarget, const char* text) {
    if (!client || !text) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    return client.DrawOverlayText(legacyTarget, text, 24.0f, 24.0f, 336.0f, 36.0f, &style);
}
```

#### C API

```c
int DrawText(const CrimsonModMenuApiV1* api, const char* text) {
    CrimsonColorRGBA color = {240, 232, 214, 255};
    CrimsonDrawTextParams style = {0};
    CrimsonDrawCommand command = {0};
    if (!api || !text || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;

    style.font_size = 18.0f;
    style.color = &color;
    command.kind = CRIMSON_DRAW_TEXT_UTF8;
    command.left = 24; command.top = 24;
    command.right = 360; command.bottom = 60;
    command.utf8 = text;
    command.text_style = &style;
    return api->submit_draw_commands(&command, 1);
}
```

<!-- sdk-tabs:end -->

Initialize the client and register the draw callback during mod startup. Keep callback state and the API table alive until unregister or unload. Load configuration before enabling the callback, save it through the chosen persistence service, check every submission result, then stop callbacks before releasing their state.

See [Text and Editors](Text.md) and [Fonts](Fonts.md).


## Drawing Lines and Curves

Line commands draw a segment with a stroke width. Polyline consumes an ordered point array and can close the contour. Bezier supports quadratic and cubic curves; Arc uses a center, radius and angle range. Curve helpers flatten curves into line segments before submission.

| Operation | Inputs | Result |
| --- | --- | --- |
| Line | Start, end, Paint | One segment. |
| Polyline | Points, count, Paint, closed flag | Connected segments. |
| Bezier | Three points for quadratic or four for cubic, Paint, optional segment count | Flattened curve segments. |
| Arc | Center, radius, start angle, end angle, Paint, optional segment count | Flattened arc segments. |

Use finite coordinates, a positive segment count and a nonnegative stroke width. The draw list owns copied path points; image and text buffers remain caller-owned until Flush completes. Unsupported blend or state values fail submission as a whole.

## Example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawCurve(const CrimsonModMenuApiV1& api) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    crimson::Paint route{{226, 168, 74, 255}, 2.0f};
    const crimson::Point points[]{{10, 60}, {35, 10}, {75, 110}, {100, 60}};
    list.Polyline(points, 4, route);
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawCurveLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide curve drawing.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int DrawCurve(const CrimsonModMenuApiV1* api) {
    CrimsonPathPoint points[4] = {{10, 60}, {35, 10}, {75, 110}, {100, 60}};
    CrimsonDrawCommand command = {0};
    if (!api || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;
    command.kind = CRIMSON_DRAW_PATH_STROKE;
    command.left = 10; command.top = 10; command.right = 100; command.bottom = 110;
    command.path_points = points; command.path_point_count = 4;
    command.stroke_width = 2;
    command.color = (CrimsonColorRGBA){226, 168, 74, 255};
    return api->submit_draw_commands(&command, 1);
}
```

<!-- sdk-tabs:end -->

Create and register the render callback during initialization, load route settings before drawing, and update its state from the documented callback thread. Persist changes through the selected host service. On a false Flush result, skip the optional route for that frame. Unregister callbacks before destroying point storage or mod state.

See [Overlays](Overlays.md).


## Drawing Shapes and Meshes

The SDK draws filled or stroked rectangles, rounded rectangles, ellipses, circles, triangles, quads and polygons. Indexed Mesh commands submit GPU triangles with per vertex color and normalized texture coordinates.

| Operation | Inputs | Result |
| --- | --- | --- |
| Rect | Top left, bottom right, Paint, optional radius | Filled or stroked rectangle. |
| Ellipse | Center, radii, Paint | Filled or stroked ellipse. |
| Polygon | Point array, count, Paint | Filled or stroked closed polygon. |
| Mesh | Vertices, indices, BGRA pixels and Paint | Indexed textured triangles with interpolated vertex color and UV. |

Mesh copies geometry into the batch. Texture pixels stay borrowed until Flush returns. Supply complete triangles, valid indices and finite coordinates and UV values in the normalized range. Empty or malformed meshes reject the batch.

## Example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawMarker(const CrimsonModMenuApiV1& api) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    crimson::Paint fill{{70, 170, 235, 220}, 0.0f};
    list.Rect({30.0f, 30.0f}, {150.0f, 90.0f}, fill, 12.0f);
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawMarkerLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide shape drawing.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int DrawMarker(const CrimsonModMenuApiV1* api) {
    CrimsonDrawCommand command = {0};
    if (!api || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;
    command.kind = CRIMSON_DRAW_FILL_ROUNDED_RECT;
    command.left = 30; command.top = 30; command.right = 150; command.bottom = 90;
    command.radius = 12;
    command.color = (CrimsonColorRGBA){70, 170, 235, 220};
    return api->submit_draw_commands(&command, 1);
}
```

<!-- sdk-tabs:end -->

Initialize the API client and register the layer before invoking the callback. Load color and geometry settings during startup. Check Flush and choose whether the marker is optional or required. Save user changes through the configured persistence API and release callback data only after unregister completes.




## Drawing Paths

PathBuilder provides MoveTo, LineTo, ArcTo, quadratic and cubic BezierTo, Close, Fill and Stroke. Curved segments are flattened to points for submission. The batch retains its own path point arrays until Flush returns.

| Operation | Inputs | Result |
| --- | --- | --- |
| MoveTo | Point | Starts a contour. |
| LineTo | Point | Adds a straight segment. |
| ArcTo | Radius and endpoint | Adds a flattened arc segment. |
| BezierTo | Control points and endpoint | Adds a quadratic or cubic curve. |
| Close | None | Connects the contour to its start. |
| Fill, Stroke | Paint | Emits the accumulated contour as filled or stroked geometry. |

Do not exceed the documented point limit. Use closed contours for fills. Invalid or nonfinite path points cause the command batch to fail atomically.

## Example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawBadge(const CrimsonModMenuApiV1& api) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    crimson::PathBuilder path(list, {50.0f, 20.0f});
    path.LineTo({110.0f, 20.0f});
    path.LineTo({80.0f, 80.0f});
    path.Close();
    path.Fill(CrimsonColorRGBA{190, 120, 40, 255});
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawBadgeLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide path drawing.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int DrawBadge(const CrimsonModMenuApiV1* api) {
    CrimsonPathPoint points[3] = {{50, 20}, {110, 20}, {80, 80}};
    CrimsonDrawCommand command = {0};
    if (!api || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;
    command.kind = CRIMSON_DRAW_PATH_FILL;
    command.left = 50; command.top = 20; command.right = 110; command.bottom = 80;
    command.path_points = points; command.path_point_count = 3;
    command.color = (CrimsonColorRGBA){190, 120, 40, 255};
    return api->submit_draw_commands(&command, 1);
}
```

<!-- sdk-tabs:end -->

Create the API client and register the draw callback during initialization. Load the badge configuration before drawing and retain callback state while registered. Check Flush, persist settings through the chosen service, and unregister before releasing mod-owned data.

See the State and Layers section above.


## Drawing Images and Masks

Image accepts a caller-owned premultiplied BGRA Surface, a destination rectangle and an optional source crop. The C++ SDK provides RoundedImage for rounded rectangle clipping and ImageQuad for four-corner mapping with an optional source crop, both backed by textured mesh submission. The C++ Surface helper provides alpha masking for pixels owned by the mod.

| Operation | Inputs | Result |
| --- | --- | --- |
| Image | Pixel pointer, width, height, stride, byte count, destination | Samples a BGRA image. |
| Cropped Image | The image inputs plus a source rectangle | Samples a source region. |
| Rounded Image | Surface, destination rectangle and radius | Records an image clipped to a rounded rectangle with six segments per corner. |
| Image Quad | Four destination corners, Surface, optional source rectangle and Paint | Maps the cropped image across two GPU triangles. |
| Mask | crimson::Surface::Mask(mask, left, top) | Multiplies the destination pixels by the alpha channel of a mod owned CPU Surface. It does not mask a GPU command batch. |

Pixel storage remains owned by the mod through Flush. Check width, height, stride and byte count for overflow before constructing commands. The command API rejects invalid image dimensions and out of range crop rectangles.

Surface masking operates on CPU owned pixel buffers before submission. The mask alpha is applied at the requested offset; pixels outside the mask image become transparent. It is useful for preparing an image, while Clip, ClipEllipse and ClipPath limit where GPU commands render.

## Example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawIcon(const CrimsonModMenuApiV1& api) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::Surface image(1, 1);
    image.Data()[0] = 20;
    image.Data()[1] = 80;
    image.Data()[2] = 220;
    image.Data()[3] = 255;
    crimson::DrawList list;
    list.Image({20.0f, 20.0f}, {84.0f, 84.0f}, image);
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawIconLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide image drawing.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int DrawImage(const CrimsonModMenuApiV1* api, const uint8_t* pixels) {
    CrimsonDrawCommand command = {0};
    if (!api || !pixels || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;
    command.kind = CRIMSON_DRAW_BGRA;
    command.left = 20; command.top = 20;
    command.right = 84; command.bottom = 84;
    command.pixel_width = 1; command.pixel_height = 1;
    command.stride = 4; command.byte_count = 4;
    command.pixels = pixels;
    return api->submit_draw_commands(&command, 1);
}
```

<!-- sdk-tabs:end -->

Initialize the API and register the layer before drawing. Load or decode image data during initialization or a worker task, keep the bytes alive through Flush, check submission success, and release the image only after the callback finishes. Persist only the image path or user setting, not a transient pixel pointer.

See the State and Layers section above.


## Drawing State and Layers

DrawList state scopes restore their state when the returned scope leaves its C++ lifetime. The current command route supports rectangular clips, elliptical clips and closed polygon ClipPath scopes. ClipPath uses even odd containment, accepts 3 to 32 finite points, and can be nested with other clips within the documented stack limits.

| Operation | Inputs | Current behavior |
| --- | --- | --- |
| Clip | Top left and bottom right | Rectangular intersection for following commands. |
| ClipEllipse | Top left and bottom right of the ellipse bounds | Antialiased elliptical mask. |
| ClipPath | Closed polygon points | Custom polygon mask with an even odd fill rule. |
| Transform | Affine transform | Accepted only by the Surface callback route. |
| Opacity | Value from 0 to 1 | Surface callbacks multiply primitive alpha; standalone GPU opacity scopes are rejected. |
| Layer | Bounds, opacity and optional filters | Surface route applies bounds and per primitive alpha. GPU route composites unfiltered layers in isolation. Filtered layers are rejected. |

An invalid state sequence, unmatched scope or unsupported feature rejects the complete command batch. Use the C++ scope object so Pop is emitted automatically. In C, emit the matching state pop yourself.

## Example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawClipped(const CrimsonModMenuApiV1& api) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    {
        auto clip = list.ClipEllipse({20.0f, 20.0f}, {180.0f, 120.0f});
        list.Rect({0.0f, 0.0f}, {200.0f, 140.0f},
                  crimson::Paint{{210, 90, 55, 255}, 0.0f});
    }
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawClippedLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide clip and layer state.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int DrawClip(const CrimsonModMenuApiV1* api) {
    CrimsonDrawCommand commands[3] = {0};
    if (!api || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;

    commands[0].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
    commands[0].left = 10; commands[0].top = 10;
    commands[0].right = 100; commands[0].bottom = 80;
    commands[1].kind = CRIMSON_DRAW_FILL_RECT;
    commands[1].left = 0; commands[1].top = 0;
    commands[1].right = 120; commands[1].bottom = 90;
    commands[1].color = (CrimsonColorRGBA){220, 80, 70, 255};
    commands[2].kind = CRIMSON_DRAW_STATE_POP;
    return api->submit_draw_commands(commands, 3);
}
```

<!-- sdk-tabs:end -->

Initialize and register the layer before the callback can run. Load clip and layout settings before drawing. Check Flush and handle rejection without retaining the list's borrowed data. Save configuration through the chosen service and unregister before releasing state.

See the Paths section above and [Safety](Safety.md).


## Drawing Paint, Gradients, and Blending

Paint groups fill color, stroke width and blend options. The GPU command route and CPU Surface helper expose the Porter Duff modes Clear, Src, Dst, SrcOver, DstOver, SrcIn, DstIn, SrcOut, DstOut, SrcAtop, DstAtop and Xor. Multiply, Screen and Add are also available. These operations use premultiplied RGBA values. A blend value does not enable a mode on a renderer that rejects it.

| Mode | Premultiplied result |
| --- | --- |
| Clear | Zero source and destination contribution. |
| Src | Source. |
| Dst | Destination. |
| SrcOver | S + D × (1 − Sa). |
| DstOver | S × (1 − Da) + D. |
| SrcIn | S × Da. |
| DstIn | D × Sa. |
| SrcOut | S × (1 − Da). |
| DstOut | D × (1 − Sa). |
| SrcAtop | S × Da + D × (1 − Sa). |
| DstAtop | S × (1 − Da) + D × Sa. |
| Xor | S × (1 − Da) + D × (1 − Sa). |
| Multiply | CPU and headless references use S × (1 − Da) + D × (1 − Sa) + S × D. The current GPU fixed-function route uses S × D + D × (1 − Sa), so it omits S × (1 − Da) on translucent destinations. |
| Screen | The color-channel screen blend; alpha uses source over. |
| Add | Source and destination channels are added and clamped by the target format. |

GradientRect is the two stop convenience command. Paint can also enable two stop interpolation on supported filled shapes, stroked shapes and paths. The GPU route supports linear, radial and conic interpolation with clamp, repeat and mirror tiling; set gradient_enabled in the paint block and provide both stop colors on the draw command.

| Parameter | Meaning |
| --- | --- |
| Color | Straight RGBA paint color. |
| Stroke width | Zero selects fill for supported shape commands; positive values select a stroke. |
| Blend | Composition mode applied to commands supported by the selected route. |
| Gradient mode | Linear, radial or conic interpolation for GradientRect and paint-enabled shapes or paths. |
| Tiling | Clamp, repeat or mirror gradient coordinates. |
| Angle, repeat scale and offset | Controls gradient direction and coordinate mapping. |

## Example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawGradient(const CrimsonModMenuApiV1& api) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    list.Gradient({24.0f, 24.0f}, {260.0f, 80.0f},
                  CrimsonColorRGBA{238, 188, 92, 255},
                  CrimsonColorRGBA{92, 120, 200, 255}, false);
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawGradientLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide paint, gradients, and blending.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int DrawGradient(const CrimsonModMenuApiV1* api) {
    CrimsonDrawPaint paint = {0};
    CrimsonDrawCommand command = {0};
    if (!api || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;

    paint.struct_size = sizeof(paint);
    paint.gradient_enabled = 1;
    paint.gradient_mode = CRIMSON_GRADIENT_LINEAR;
    paint.gradient_tiling = CRIMSON_GRADIENT_CLAMP;
    command.kind = CRIMSON_DRAW_FILL_RECT_GRADIENT;
    command.left = 20; command.top = 20;
    command.right = 180; command.bottom = 70;
    command.color = (CrimsonColorRGBA){230, 150, 70, 255};
    command.color_secondary = (CrimsonColorRGBA){60, 110, 190, 255};
    command.paint = &paint;
    return api->submit_draw_commands(&command, 1);
}
```

<!-- sdk-tabs:end -->

Initialize the API client and layer, load paint preferences at startup, and keep callback state alive through submission. Check the result and use a solid fill fallback if an older host rejects the gradient. Save settings through the selected persistence service and unregister before cleanup.

See the Effects and Surfaces section above.


## Drawing Effects and Surfaces

Effect support depends on the operation used. The C++ Surface helper processes mod-owned CPU pixels. The GPU command route supports unfiltered isolated layers, but currently rejects layer filter descriptors, game frame capture, named offscreen surfaces, surface sampling and readback.

| Effect | C++ Surface helper | GPU command layer |
| --- | --- | --- |
| Gaussian blur | Supported on caller-owned pixels | Rejected |
| Backdrop blur | Supported when the mod supplies a background Surface | Game frame capture is rejected |
| Drop shadow | Supported on caller-owned pixels | Rejected |
| Color matrix | Supported on caller-owned pixels | Rejected |
| Gradient and tiling | Supported on caller-owned images | GradientRect supports linear, radial, conic, clamp, repeat and mirror modes |
| Blend modes | Surface composites with Porter Duff and color blend modes | Normal, Multiply, Screen, Add, DstOut, DstIn and SrcIn |
| Named GPU offscreen surface | Not available | Not available |
| Pixel readback | The mod can read its own Surface pixels | Host render target readback is not available |

Surface blur and filters only read pixels already owned by the mod. BackdropBlur does not capture the game image. A filtered layer or game frame request is rejected during whole batch validation, so submit_draw_commands returns zero and none of the commands render. Offscreen scope and surface region commands are rejected by the command executor, log a rate limited diagnostic, and also return failure for the batch. Use a simpler fallback or skip the affected feature.

## CPU surface workflow

Create a Surface outside the per frame callback, fill it from mod-owned data, apply any needed CPU effect when the source changes, then submit it with DrawList::Image. Surface stores premultiplied BGRA pixels. Expensive blur and color matrix work belongs on a worker thread when its inputs are thread-safe. Keep the Surface alive until Flush returns.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool DrawPreparedEffect(const CrimsonModMenuApiV1& api, crimson::Surface& prepared) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    list.Image({32.0f, 32.0f},
               {32.0f + static_cast<float>(prepared.Width()),
                32.0f + static_cast<float>(prepared.Height())},
               prepared);
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool DrawPreparedEffectLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide GPU effects and offscreen surfaces.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int RequestBlur(const CrimsonModMenuApiV1* api) {
    CrimsonLayerFilter filter = {0};
    CrimsonLayerEffect layer = {0};
    CrimsonDrawPaint paint = {0};
    CrimsonDrawCommand commands[3] = {0};
    if (!api || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;

    filter.struct_size = sizeof(filter);
    filter.kind = CRIMSON_LAYER_BLUR;
    filter.radius = 8.0f;
    filter.quality = 0.5f;
    filter.edge = CRIMSON_BLUR_EDGE_CLAMP;
    layer.struct_size = sizeof(layer);
    layer.left = 20; layer.top = 20;
    layer.right = 180; layer.bottom = 90;
    layer.opacity = 1.0f;
    layer.filter_count = 1;
    layer.filters = &filter;
    paint.struct_size = sizeof(paint);
    paint.layer = &layer;
    commands[0].kind = CRIMSON_DRAW_LAYER_BEGIN;
    commands[0].left = layer.left; commands[0].top = layer.top;
    commands[0].right = layer.right; commands[0].bottom = layer.bottom;
    commands[0].paint = &paint;
    commands[1].kind = CRIMSON_DRAW_FILL_RECT;
    commands[1].left = layer.left; commands[1].top = layer.top;
    commands[1].right = layer.right; commands[1].bottom = layer.bottom;
    commands[1].color = (CrimsonColorRGBA){50, 80, 120, 220};
    commands[2].kind = CRIMSON_DRAW_LAYER_END;
    return api->submit_draw_commands(commands, 3);
}
```

<!-- sdk-tabs:end -->

Initialize and register the drawing callback after connecting to Crimson Mod Menu. Load effect settings before preparing pixels. Treat a failed command submission as an unsupported route, persist user choices through the selected service, and unregister callbacks before destroying prepared surfaces.

See the Paint and Images sections above.


## Drawing Resources and Submission

Every public drawing operation is reached through the existing CrimsonModMenuApiV1 table. Check submit_draw_commands with CRIMSON_API_HAS before use. The C++ DrawList wrapper owns copied path and mesh geometry, style blocks and layer descriptions. Strings, text styles, Surface images and raw C API pointers remain borrowed through the synchronous submission call.

Flush submits the recorded batch atomically. A true result means the host accepted the command batch. A false result means no part of that batch was submitted. Flush clears the list after either result, so rebuild commands before a retry. Keep a fallback for optional drawing effects on older hosts.

| Resource | Ownership rule |
| --- | --- |
| DrawList path points and mesh vertices | Copied when recorded. |
| Mesh texture pixels and Surface image | Borrowed until Flush returns. |
| Text and wide string | Borrowed until Flush returns. |
| Text style and custom family name | Borrowed until Flush returns. |
| C command array and nested pointers | Borrowed for the synchronous API call. |
| Font metadata returned by FontInfo | Copy the returned metadata before the next API call when required by its contract. |

## Example

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool SubmitFrame(const CrimsonModMenuApiV1& api, std::string_view label) {
    if (!CRIMSON_API_HAS(api, submit_draw_commands)) return false;
    crimson::DrawList list;
    const std::string text(label);
    list.Rect({12.0f, 12.0f}, {28.0f, 28.0f}, crimson::Paint{{255, 255, 255, 255}, 0.0f}, 4.0f);
    list.Text({36.0f, 12.0f}, {300.0f, 42.0f}, text.c_str());
    const bool submitted = list.Flush(api);
    list.Clear();
    return submitted;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool SubmitFrameLegacy(const crimson::Client& client, void* legacyTarget) {
    if (!client) return false;
    CrimsonColorRGBA color{240, 232, 214, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 18.0f;
    style.color = &color;
    const bool oldTextPathAvailable = client.DrawOverlayText(
        legacyTarget, "Legacy SDK does not provide command batch submission.", 24.0f, 24.0f, 420.0f, 36.0f, &style);
    (void)oldTextPathAvailable;
    return false; // The legacy text fallback does not implement this drawing feature.
}
```

#### C API

```c
int SubmitFrame(const CrimsonModMenuApiV1* api, const char* label) {
    CrimsonColorRGBA color = {255, 255, 255, 255};
    CrimsonDrawTextParams style = {0};
    CrimsonDrawCommand commands[2] = {0};
    if (!api || !label || !CRIMSON_API_HAS(*api, submit_draw_commands)) return 0;
    style.font_size = 18.0f; style.color = &color;
    commands[0].kind = CRIMSON_DRAW_FILL_ROUNDED_RECT;
    commands[0].left = 12; commands[0].top = 12; commands[0].right = 28; commands[0].bottom = 28;
    commands[0].radius = 4; commands[0].color = color;
    commands[1].kind = CRIMSON_DRAW_TEXT_UTF8;
    commands[1].left = 36; commands[1].top = 12; commands[1].right = 300; commands[1].bottom = 42;
    commands[1].utf8 = label; commands[1].text_style = &style;
    return api->submit_draw_commands(commands, 2);
}
```

<!-- sdk-tabs:end -->

Initialize the client and register callbacks during mod startup. Load saved display settings before the first draw, keep text and image storage alive through Flush, and check the returned result. Save changed preferences through the selected persistence service. During unload, stop or unregister callbacks before releasing the client, image buffers and callback state.

See [Safety](Safety.md) and [C++ Client and Helpers](Cpp.md).


## Deprecated drawing compatibility

The Legacy 1.1.0 SDK exposed direct text drawing only. It had no curve, shape, path, image, clip, layer, paint, filter, or command batch API. Old source that uses retired drawing names receives compiler deprecation warnings when recompiled with the current SDK headers; compiling with the original 1.1.0 headers does not provide those newer warnings. Previously compiled binaries retain their old callable slots for ABI compatibility. On current hosts, calls through those slots return false and produce one rate limited diagnostic per slot. They do not enter the new renderer or disable unrelated mod features. Migrate drawing to the Latest C++ SDK or C API command batches through the same CrimsonModMenuApiV1 table. The legacy variants above only show how to detect an old text path; they are not a rendering recommendation.
