# Rendering and display

Crimson Mod Menu provides Present and DirectComposition for the menu and command overlays. Change the renderer under General, Configuration & Saving, then restart the game. The same setting is available in CrimsonModMenu.ini. See [renderer settings](Configuration.md#switching-the-overlay-renderer).

| Renderer | When to use it | Registered layers |
| --- | --- | --- |
| Present | Use the default when the menu and overlays display correctly with the game renderer. | Supports command and native Present callbacks. |
| DirectComposition | Try this when another overlay or graphics tool interferes with in-game presentation. | Supports command callbacks. Native game Present callbacks and game-frame sampling are unavailable. |

See [drawing layers](Overlays.md) for callback responsibilities and the conditions for submitting a layer. An API table member can be present even when the active renderer cannot provide a particular effect. Prepare a fallback and check the result of the actual request.

## Drawing command support

The SDK collects commands and submits them through the existing CrimsonModMenuApiV1 table. The host copies command data synchronously, so arrays and strings only need to remain valid until submit_draw_commands returns. The same public submission entry is used by the compact performance overlay.

| Capability | Current behavior |
| --- | --- |
| Text, lines, rectangles, rounded rectangles, ellipses, BGRA images and polygon paths | Supported by both routes. Text uses the active game-language font stack and then installed font fallback. |
| Rectangular, elliptical and polygon clip scopes | Both GPU routes support eight combined nested scopes, including up to four polygon paths with at most 32 vertices each. Ellipse and polygon edges receive one pixel antialiasing. |
| Affine transform and opacity scopes | Transform scopes are accepted only by the Surface callback. The Surface callback applies opacity per primitive; the GPU batch rejects transform and opacity scopes. |
| Two-stop linear gradient | Supported by the Surface callback and GPU batch. |
| Radial and conic gradients, repeat and mirror tiling | The GPU batch implements these modes through the paint parameters. |
| Normal, Multiply, Screen, Add, DstOut, DstIn and SrcIn blending | Applied by the GPU command batch when supplied through CrimsonDrawPaint. |
| Layer bounds and opacity | Both routes accept layer scopes. The Surface callback clips the bounded area and applies opacity per primitive, and the GPU batch isolates the content offscreen and composites it back. |
| Indexed textured meshes | The drawer builds them, but the host command consumer refuses the mesh command, so a submission that carries one returns zero. |
| Layer filter chains, including blur, shadow, tint, noise and color matrix | Descriptors are declared and accepted by the command consumer. The GPU renderers refuse a batch that carries a filtered layer, and the Surface route draws the layer without filters and logs once. |
| Game-frame backdrop sampling | Rejected by all current hosts because no game-frame sampler is connected to the drawing API. |
| Named offscreen surfaces and drawing a stored surface back as an image | Not implemented. These commands are rejected. Pixel readback is unavailable. |

Check the return value of every submission. A failed submission means the requested command batch was not accepted; draw a fallback only when the mod can preserve the intended behavior. Do not assume a declared enum or a populated function-table slot means the active renderer implements the effect. The table above describes behavior currently observable by mods.

## Text and scale

The menu chooses the game font for the active language and falls back to installed fonts. For host-rendered text use a null custom_font_family. Overlay positions use screen pixels. The menu, custom rows and custom pages use virtual coordinates and scale with the viewport. See [fonts](Fonts.md) and [custom pages](Pages.md).

## HDR output

Overlay render contexts report hdr_mode (0 for SDR, 1 for scRGB, 2 for HDR10 PQ) and paper_white_nits so a mod can adapt its colors; see [render callback](Overlays.md#render-callback). Native HDR10 batches are composited in linear light: the host decodes the scene and the overlay into linear light, blends there, and encodes the final PQ value, so panels and text keep their intended contrast in HDR10 instead of being composited as raw SDR values.

## Verifying display and performance

Test the same view with the menu closed and open. Keep resolution, HDR mode, frame generation and Wine or Proton version fixed between comparisons. Verify the menu and registered overlays after changing window size and restarting the game with each renderer. In HDR, check text contrast and panel colors against the same scene before and after changing display mode.

Enable Record performance diagnostics to compare the host and mod drawing costs separately. The compact performance overlay adds a white frame rate history line. For a rendering problem include the renderer selection, display mode and the affected view. See [performance diagnostics](Usage.md#read-performance-diagnostics) and [troubleshooting](Troubleshooting.md).
