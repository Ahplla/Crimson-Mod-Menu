# Rendering

Crimson Mod Menu has two drawing paths in the same build. The native path records drawing as GPU instances and submits one instanced draw per back buffer. The Direct2D path draws the menu and several host surfaces through Direct2D and DirectWrite into an offscreen texture that the native compositor then samples. This page describes both, what is already on the native path, and what is not.

Sources are cited as path:line against the current working tree so each claim can be checked in the code.

## Architecture

### Frame planning

One frame is planned before it is drawn. A frame is needed when the menu is open or closing, the radial menu is visible, a toast or dialog exists, the compact performance overlay is enabled, or any enabled overlay or present layer exists (`src/overlay/cmm_overlay.cpp:383-396`). Two shortcuts avoid the Direct2D menu work:

| Flag | Set when | Result |
| --- | --- | --- |
| `nativeHudOnlyFrame` | the compact performance overlay is enabled and no menu, dialog, toast or overlay layer needs drawing (`src/overlay/cmm_overlay.cpp:393`) | the frame is drawn and submitted as native instances only (`src/overlay/hook/cmm_present_compositor.cpp:1642`) |
| `nativeOnlyFrame` | only present layers are registered, with no menu work and no composition backend (`src/overlay/cmm_overlay.cpp:394`) | the present layers draw through their own swap chain and no overlay batch is submitted (`src/overlay/hook/cmm_present_compositor.cpp:1637-1641`) |

Any other frame draws the menu through Direct2D first and composites the result. The compact overlay is also replayed through Direct2D when a menu frame runs, because it submits its commands with a Direct2D target installed (`src/overlay/cmm_overlay.cpp:524-533`).

### One batch, one instanced draw

`GpuDrawBatch` is a CPU-side list of instances (`src/rendering/cmm_gpu_draw.h:18-160`). Each instance is five `float4` values, 80 bytes:

| Field | Meaning |
| --- | --- |
| `bounds` | left, top, right, bottom in physical pixels, or the two endpoints for a line |
| `color` | straight RGBA in 0..1 |
| `params` | kind, stroke width, corner radius, gradient axis |
| `texture` | atlas UV rectangle, or the second gradient stop |
| `clip` | clip box left, top, right, bottom; an empty box means no clipping |

The batch accepts at most 32768 instances (`src/rendering/cmm_gpu_draw.h:26`). Both backends draw it with six vertices per instance and no vertex buffer:

- D3D11: `DrawInstanced(6, instances, 0, 0)` (`src/rendering/cmm_gpu_draw.cpp:658`).
- D3D12: `DrawInstanced(6, instances, 0, 0)` (`src/rendering/cmm_gpu_draw.cpp:891`).

The vertex shader builds the quad from `SV_VertexID` and reads the instance with `SV_InstanceID` (`src/rendering/cmm_gpu_draw.cpp:56-79`). For kinds 0 and 1 it expands the box by one pixel plus half the stroke, and for kind 2 it builds a padded quad along the segment, so the pixel shader has room for analytic edge coverage. The pixel shader applies coverage as `saturate(0.5 - distance)`, with stroke coverage taken from `abs(distance) - stroke * 0.5` (`src/rendering/cmm_gpu_draw.cpp:112-130`). One shader pair serves both backends and every device; the bytecode is compiled once through `std::call_once` (`src/rendering/cmm_gpu_draw.cpp:139-154`).

The two submit branches are exclusive. A frame submitted as instances costs exactly one instanced draw on the back buffer, plus a full-screen clear only when the caller asks for one (`src/overlay/hook/cmm_present_compositor.cpp:1235-1250`, `:1241-1244`). A frame drawn through Direct2D does not use the instanced path at all: it costs whatever Direct2D records plus one full-screen triangle that composites the offscreen overlay (`src/overlay/hook/cmm_present_compositor.cpp:1252-1266`, `:1317`).

### Instance kinds

| Kind | `params.x` | What the shader does | Emitted by |
| --- | --- | --- | --- |
| 0 | rect or rounded rect | signed distance to a box, minus the corner radius when one is set | mod rect and rounded-rect commands (`src/rendering/cmm_gpu_draw.cpp:251-263`), `Surface` shapes (`src/rendering/cmm_gfx.cpp:163-236`) |
| 1 | ellipse | normalised distance `length(d / halfSize)` scaled back to pixels | mod ellipse commands, `Surface::FillEllipse` and `DrawEllipse` (`src/rendering/cmm_gfx.cpp:198-209`) |
| 2 | line | distance from the pixel to the segment, with the padded quad built in the vertex shader | mod line commands, `Surface::DrawLine` (`src/rendering/cmm_gfx.cpp:212-217`) |
| 3 | image | samples `atlas` (t1), clamps UVs half a texel inwards, un-premultiplies | mod BGRA commands (`src/rendering/cmm_gpu_draw.cpp:265-279`) |
| 4 | glyph | samples `atlas` (t1) and multiplies only alpha into the instance colour | text commands (`:343-377`), laid-out text (`:467-524`) |
| 5 | gradient | interpolates from `color` to the stop held in `texture`, along X or Y from `params.z` | `GpuDrawBatch::Gradient` (`:394-406`), `Surface::FillGradient` (`src/rendering/cmm_gfx.cpp:219-224`) |
| 6 | resident UI bitmap | samples `uiAtlas` (t2), multiplies by the instance tint, stays premultiplied | `GpuDrawBatch::UiQuad` (`:445-465`), `Surface::FillBitmap` (`src/rendering/cmm_gfx.cpp:238-247`) |

The kind field is read in the pixel shader in the order 6, 5, then 3 and above, then shapes (`src/rendering/cmm_gpu_draw.cpp:82-136`).

Clipping is a per-instance box in screen pixels. The pixel shader discards outside `clip.xy` to `clip.zw` when the box is non-empty (`src/rendering/cmm_gpu_draw.cpp:86`). `Surface` intersects nested clips on the CPU before recording, so the shader sees one box per instance (`src/rendering/cmm_gfx.cpp:284-291`).

### Where the atlases live

| Atlas | Size | Format | Bound as | Contents |
| --- | --- | --- | --- | --- |
| Shared glyph and image atlas | 2048 × 2048 (`src/rendering/cmm_gpu_draw.h:20-21`) | B8G8R8A8_UNORM, 8192-byte rows, 16 MiB | `atlas`, t1 (`src/rendering/cmm_gpu_draw.cpp:48`) | glyph coverage in the top half, one-frame images growing up from the bottom |
| Resident UI atlas | 2048 × 2048 (`src/rendering/cmm_gpu_draw.h:24-25`) | B8G8R8A8_UNORM, 8192-byte rows, 16 MiB | `uiAtlas`, t2 (`src/rendering/cmm_gpu_draw.cpp:49`) | premultiplied UI bitmaps such as game atlas pages and pre-rendered surfaces |

The glyph half is 1024 rows. `Begin` drops the whole glyph region and bumps the glyph revision once the shelf cursor reaches 1024 (`src/rendering/cmm_gpu_draw.cpp:188-200`). Images are allocated upward from row 2048 and grow towards the glyph region, so a frame with too many images fails allocation instead of overwriting glyphs (`src/rendering/cmm_gpu_draw.cpp:202-228`). Glyph masks are coverage only and are written as four identical bytes per pixel, which keeps the atlas premultiplied (`src/rendering/cmm_gpu_draw.cpp:289-298`).

The UI atlas uses shelf packing. When a bitmap does not fit, the atlas is cleared, repacked from scratch and its revision is incremented (`src/rendering/cmm_gpu_draw.cpp:408-443`). Bitmaps are keyed by pointer and skipped when both the key and the revision match, so drawing the same surface twice in a frame does not re-upload it (`src/rendering/cmm_gpu_draw.cpp:413`).

D3D11 keeps one texture per atlas, created on demand (`src/rendering/cmm_gpu_draw.cpp:568-598`). D3D12 keeps a default-heap atlas texture per frame slot, creates its upload buffer on demand, and holds the shared UI atlas outside the slot ring in the last descriptor of the heap so slot indices stay fixed (`src/rendering/cmm_gpu_draw.cpp:665-725`, `:726-756`, `:758-811`).

### Text

Text reaches the batch in two ways: a mod draw command with a string, which is shaped line by line (`src/rendering/cmm_gpu_draw.cpp:300-341`, `:343-377`), or a laid-out paragraph, which is drawn glyph by glyph (`src/rendering/cmm_gpu_draw.cpp:467-524`).

Both routes use `NativeFont`, which owns the input font bytes and carries a FreeType face and a HarfBuzz font (`src/rendering/cmm_native_text.cpp:64-75`, `:101-119`). Shaping is SheenBidi for ordering plus HarfBuzz for glyphs: the line is split into visual bidi runs, each run is split into script spans with `SBScriptLocator`, right-to-left runs reverse their span order, and each span is shaped with `hb_shape` (`src/rendering/cmm_native_text.cpp:121-176`). Glyph masks come from FreeType with `FT_LOAD_NO_HINTING` and grayscale rendering only (`src/rendering/cmm_native_text.cpp:179-203`). Vertical metrics come from the size metrics of the face (`src/rendering/cmm_native_text.cpp:205-218`), and per-character coverage is answered through `FT_Get_Char_Index` (`:220-222`).

`TextLayout` builds the multi-line result: paragraph splitting on `\r\n`, `\n` and `\r`, per-character font fallback through the `FontStack`, break decisions after whitespace, around East Asian wide glyphs or after a hyphen, line and paragraph alignment, wrapping, and hit testing in UTF-16 offsets so the numbers match the DirectWrite callers it replaces (`src/rendering/cmm_text_layout.h:1-11`, `src/rendering/cmm_text_layout.cpp:136-310`). Decoration is a flag rather than a separate type: 0 plain, 1 shadow at +2/+2, 2 stroke from four one-pixel offsets (`src/rendering/cmm_gpu_draw.cpp:475-476`, `:516-523`).

### HDR white level

The instance shader has no knowledge of the swap-chain format. It receives one scalar, `white`, in the frame constant buffer (`src/rendering/cmm_gpu_draw.cpp:51`), and applies it only when it is non-zero:

```
if (white > 0) color.rgb = LinearSrgb(color.rgb) * (white / 80.0);
```

This appears once for kind 6 (`src/rendering/cmm_gpu_draw.cpp:92`) and once for every other kind (`src/rendering/cmm_gpu_draw.cpp:132`). The value is the display's SDR white level in nits and 80 is the scRGB reference white, so the multiply places a UI colour at its intended brightness in a linear scRGB target.

The compositor supplies the value: `white` is zero in SDR mode and the monitor's SDR white level once the mode is above 0.5 (`src/overlay/hook/cmm_present_compositor.cpp:1245`, `:1401`). The level is queried per monitor and defaults to 200 nits when the query fails (`src/overlay/hook/cmm_present_compositor.cpp:443-459`, `src/overlay/hook/cmm_present_backend.h:200`).

## Colour spaces and swap-chain paths

The mode is decided once per binding from the buffer format and the colour space the hook observed: SDR sRGB by default, FP16 buffers take scRGB, and 10-bit UNORM buffers take HDR10 PQ Full (`src/overlay/hook/cmm_present_compositor.cpp:408-426`). Four colour spaces are accepted (`src/overlay/hook/cmm_present_compositor.cpp:89-94`).

| Colour space | Mode | White level | Compositing | Native instances drawn |
| --- | --- | --- | --- | --- |
| `RGB_FULL_G22_NONE_P709` | 0, SDR | none | premultiplied-alpha blend in the back buffer | yes |
| `RGB_FULL_G10_NONE_P709` | 1, scRGB | monitor SDR white, nits | premultiplied-alpha blend, shader output linear | yes |
| `RGB_FULL_G2084_NONE_P2020` | 2, HDR10 PQ Full | monitor SDR white, nits | back buffer copied to a scene texture, shader decodes, composites and re-encodes PQ, overwrite blend | no |
| `RGB_STUDIO_G2084_NONE_P2020` | 2, HDR10 PQ Studio | monitor SDR white, nits | same as Full, with the 64/1023 to 940/1023 range handled in the shader | no |

Native instances are only reachable in modes 0 and 1: the HUD-only shortcut requires a mode below 1.5 (`src/overlay/hook/cmm_present_compositor.cpp:1642`), and the DirectComposition path binds SDR explicitly (`src/overlay/cmm_dcomp_device.cpp:391`).

| Path | Owner of the back buffer | Colour spaces it serves | Per-frame cost |
| --- | --- | --- | --- |
| D3D12 Present hook | the game's swap chain; the backend creates an RTV each frame (`src/overlay/hook/cmm_present_compositor.cpp:1236-1240`) | SDR sRGB, scRGB, HDR10 PQ Full and Studio | `GetBuffer` plus `CreateRenderTargetView`; slot selection over 8 slots with a bounded 8 ms wait when all are busy (`src/overlay/hook/cmm_present_backend.h:53-57`, `src/overlay/hook/cmm_present_compositor.cpp:1161-1189`); one allocator and list reset; instance copy of n × 80 bytes into a persistent per-slot upload buffer; glyph rows copied only when the glyph revision changes or the row count grows (`src/rendering/cmm_gpu_draw.cpp:832-866`); 16 MiB UI atlas copy only when its revision changes (`:789-810`); two barriers; one `DrawInstanced(6, n)` (`:891`); one fence signal. Memory: up to 8 slots, each with 2.5 MiB of instance upload plus, once an atlas is used, a 16 MiB upload buffer and a 16 MiB atlas texture, and one shared 16 MiB UI atlas with a 16 MiB upload buffer (`src/rendering/cmm_gpu_draw.cpp:726-811`) |
| D3D11 Present hook | the game's swap chain; `GetBuffer(0)` and the RTV are released before returning (`src/overlay/hook/cmm_present_compositor.cpp:1380-1385`, `:1451-1453`) | SDR sRGB, scRGB, HDR10 PQ Full and Studio | `GetBuffer` plus `CreateRenderTargetView`; one `UpdateSubresource` of the instance range; `UpdateSubresource` of glyph rows on a revision change; a full 16 MiB `UpdateSubresource` of the UI atlas on a revision change (`src/rendering/cmm_gpu_draw.cpp:600-663`); one `DrawInstanced(6, n)` (`:658`); `FinishCommandList` plus `ExecuteCommandList` on the game's immediate context, or a device-context state swap on single-threaded devices (`src/overlay/hook/cmm_present_compositor.cpp:1374-1454`, `:1444-1450`) |
| DirectComposition | an `IDCompositionSurface` for the menu, plus a separate composition swap chain for native HUD frames (`src/rendering/cmm_native_composition.cpp:16-29`, `:32-49`) | SDR sRGB only in this path (`src/overlay/cmm_dcomp_device.cpp:391`) | the menu frame draws into a D2D frame bitmap, then `BeginDraw`, `DrawImage` with `SOURCE_COPY` over the whole surface, `EndDraw` and `Commit` (`src/overlay/cmm_dcomp_device.cpp:444-491`); HUD-only frames use their own D3D12 device, queue and 3-buffer premultiplied flip swap chain (`:370-396`), submit one native batch and present with `DXGI_PRESENT_DO_NOT_WAIT` (`:399-420`); the chain is rebuilt when the size changes or the device is removed (`:370-380`) |

When the menu itself is drawn on the D3D12 path, the frame also pays for a full-surface copy or sample of the overlay texture and one composite triangle, and in HDR10 PQ a `CopyResource` of the entire back buffer into the scene texture first (`src/overlay/hook/cmm_present_compositor.cpp:1252-1266`, `:1317`).

## Migration status

Which host surface draws where today. The count column is Direct2D and DirectWrite reference lines per file; the note under the table gives the command that produced them.

| Host surface | Path today | Where it is decided | Counted lines |
| --- | --- | --- | --- |
| Compact performance overlay, HUD-only frame | native instances, one draw call | `src/overlay/hook/cmm_present_compositor.cpp:1585-1611` builds `m_nativeHudBatch` inside a `GpuDrawScope` and submits it; the frame is selected at `src/overlay/cmm_overlay.cpp:393` | 0 in `cmm_ui_hud.cpp` |
| Mod draw-command API | native instances when a GPU sink is installed, Direct2D otherwise | `src/api/cmm_api_v1.cpp:418-437` prefers the installed sink; the only installer is the native HUD submit at `src/overlay/hook/cmm_present_compositor.cpp:1602-1605` | 14 |
| DirectComposition test path | composition swap chain plus one native batch | `src/overlay/cmm_dcomp_device.cpp:370-420`, exercised by `TestNativeComposition` | 17 |
| Menu body | Direct2D and DirectWrite | `src/overlay/ui/cmm_ui_widgets.cpp`, `src/overlay/ui/cmm_ui_controller.cpp` | 217 and 53 |
| Theme text decoration and text cache | Direct2D and DirectWrite | `src/overlay/ui/cmm_ui_theme.cpp:67`, `:231`, brushes at `src/overlay/ui/cmm_ui_theme.h:344`, `:350` | 190 plus 166 in the header |
| Radial menu | Direct2D | `src/overlay/ui/cmm_radial_menu.cpp:1275`, `:1495` | 33 plus 14 in the header |
| Dialogs | Direct2D | `src/overlay/ui/cmm_ui_dialog.cpp:35`, `:190` | 9 |
| Toasts | Direct2D | `src/overlay/ui/cmm_ui_toast.cpp:8` | 23 |
| Font preview | Direct2D | `src/overlay/ui/cmm_ui_font_preview.cpp:155` | 4 plus 3 in the header |
| Chart | Direct2D | `src/overlay/ui/cmm_ui_chart.cpp:21`, `:69`, `:136` | 32 |

The remaining 261 counted lines sit outside those surfaces: the game atlas decode in `src/overlay/cmm_overlay_assets.cpp` (91) with its header (61), the renderer facade (24 plus 3 in its header), the four-way control (19 plus 5 in its header), `src/overlay/ui/cmm_ui_controller.h` (10), `src/overlay/cmm_overlay.cpp` (8), `src/overlay/cmm_about_puzzle.h` (8), `src/overlay/ui/cmm_ui_shader.h` (6), `src/overlay/hook/cmm_present_compositor.cpp` (6), `src/overlay/ui/cmm_ui_widgets.h` (4), `src/overlay/hook/cmm_present_backend.h` (4), the UI model (3 plus 1), the DirectComposition target record (3 plus 3), the text editor API (1) and the external text editor header (1). Together with the table rows that is 1036 lines across 32 files.

The counts come from this command, run in the repository root, which counts non-comment lines matching `ID2D1`, `IDWrite`, `D2D1::` or `DWRITE_` per file:

```text
for f in $(grep -rIl -E "ID2D1|IDWrite|D2D1::|DWRITE_" src/); do n=$(grep -E "ID2D1|IDWrite|D2D1::|DWRITE_" "$f" | grep -v -E "^\s*(//|/\*|\*)" | wc -l); [ "$n" -gt 0 ] && echo "$n $f"; done | sort -rn
```

Its output is 32 files and 1036 counted lines, led by `src/overlay/ui/cmm_ui_widgets.cpp` at 217, `src/overlay/ui/cmm_ui_theme.cpp` at 190, `src/overlay/ui/cmm_ui_theme.h` at 166, `src/overlay/cmm_overlay_assets.cpp` at 91 and `src/overlay/cmm_overlay_assets.h` at 61.

### The gfx drawing target

`cmm::gfx::Surface` is the drawing target the host UI is being moved onto. It keeps the Direct2D call shape — brushes, bitmaps, text formats, text layouts, transforms, axis-aligned clips, layers, gradient fills, opacity masks — and folds each call into instances of one batch (`src/rendering/cmm_gfx.h:199-295`, `src/rendering/cmm_gfx.cpp:162-304`). Reference counting keeps the existing `AddRef`/`Release` habit for brushes, bitmaps and layouts (`src/rendering/cmm_gfx.h:45-60`).

It is not in use by the host yet. Only `src/rendering/cmm_gfx.cpp` and `tests/unit_tests/test_gfx_surface.cpp` include it; no menu, dialog, toast, chart, radial-menu or preview module references `cmm::gfx` at all. It is compiled into the host and the unit tests (`CMakeLists.txt:127`, `tests/unit_tests/CMakeLists.txt:120`).

## What the Direct2D route costs on Proton

The menu body still rasterizes through Direct2D and DirectWrite, so a menu frame still pays for Direct2D recording, text layout and glyph rasterization before the native compositor sees a pixel. On top of that, the Direct2D target is not on the D3D12 device that owns the swap chain:

1. The backend creates its own D3D11 device, draws the overlay into a texture on it, and hands the result to D3D12 through a cross-device shared texture (`src/overlay/hook/cmm_present_compositor.cpp:566-600`, `:634-676`). The shared texture is opened on the D3D12 device and sampled directly, so this case costs one full-screen texture sample per frame and no copy.
2. When the shared handle cannot be created — the comment names DXVK and VKD3D-Proton — the backend keeps the same D3D11 drawing but adds two staging textures and an asynchronous readback: each frame copies the D3D11 overlay into a staging texture, then maps the previous staging texture without waiting and copies rows into a CPU buffer (`src/overlay/hook/cmm_present_compositor.cpp:634-676`, `:1526-1548`). Only a completed readback bumps the upload generation, and only a new generation is uploaded to D3D12 (`:1211-1220`, `:1252-1266`). The steady-state cost is two full-surface GPU copies plus a CPU row copy of `width * height * 4` bytes per frame, which is 8.3 MB per frame at 1920×1080.
3. Shared fences between the two devices are also optional. When they cannot be created the code keeps the shared texture and falls back to a flush for synchronisation (`src/overlay/hook/cmm_present_compositor.cpp:692-700`, `:1557`).

None of this is measured here. The repository holds no Proton frame-time or HDR capture; the only record of Proton behaviour is the comments above and the player-facing advice to compare menu-closed and menu-open diagnostics in `wiki/Troubleshooting.md:23-25`.

## Invariants

These are the properties the code relies on. Each is either enforced in one place or protected by a test.

- No back buffer reference across frames. The D3D12 path fetches the current back buffer inside the submit and releases it on return, with the RTV rewritten every frame (`src/overlay/hook/cmm_present_compositor.cpp:1203-1207`, `:1236-1240`). The D3D11 path releases the buffer and the RTV on every exit path (`:1380-1385`, `:1451-1453`). The reason is stated at `src/overlay/hook/cmm_present_backend.h:258-259`: a held reference makes `ResizeBuffers` and swap-chain recreation fail.
- One draw call. The overlay batch is always submitted as a single instanced draw (`src/rendering/cmm_gpu_draw.cpp:658`, `:891`), and a frame that comes from Direct2D is always a single composite triangle (`src/overlay/hook/cmm_present_compositor.cpp:1317`). Transforms, clipping, layer opacity and gradient stops fold into instance fields on the CPU rather than into extra passes (`src/rendering/cmm_gfx.cpp:162-304`, `src/rendering/cmm_gpu_draw.cpp:394-406`).
- Glyph cache keyed by face, glyph and size. Laid-out text keys on font index, size in 1/64 px and glyph index: `(font << 56) | (round(size * 64) << 32) | glyph` (`src/rendering/cmm_gpu_draw.cpp:489-491`). Text from mod commands keys on size and glyph only, because that path has a single bound face (`:353`). Changing the bound font clears the cache and bumps the glyph revision (`:180-186`).
- Resident UI atlas re-uploads only on a revision change. The revision increments only when bitmap content is added or the atlas is repacked (`src/rendering/cmm_gpu_draw.cpp:408-443`), and both backends compare it before uploading (`:629`, `:789`).
- The batch is all or nothing. A rejected command rolls the instance list back to the length it had before the batch and marks the batch as not fully accepted (`src/rendering/cmm_gpu_draw.cpp:378-392`); both `Record` implementations refuse to draw an incomplete batch (`:600-602`, `:813-815`).
- The GPU submit fails closed. A removed device or a failed fence signal stops further submission until a rebind (`src/overlay/hook/cmm_present_compositor.cpp:1153-1159`, `:1364-1368`).

## Verification

| Test | What it proves |
| --- | --- |
| `TestNativeDraw11` (`tests/unit_tests/test_dcomp_backend.cpp:171-217`) | `GpuDraw11` records a fill-ellipse instance onto a deferred context, and the executed result reads back as premultiplied colour at the centre (128 blue and 128 alpha) with a transparent corner. This covers the shape path, the premultiplied blend state, the instance buffer and the deferred-context recording the D3D11 submit path uses. |
| `TestNativeComposition` (`tests/unit_tests/test_dcomp_backend.cpp:221-353`) | Creates a DirectComposition-owned swap chain through `NativeComposition::Initialize` on a 64×48 window, checks the buffer size and BGRA format, then records one `GpuDraw12` batch containing a rounded rect, a 1×1 image and a glyph, reads the back buffer back and verifies each: rect blue and alpha at 255 with green at 0, image green above 240 with blue below 10, and text coverage present. It finishes with a real `Present`. It skips when no hardware D3D12 device exists. |
| `TestPresentBackendBackBufferLifetime` (`tests/unit_tests/test_present_backend.cpp:140-292`) | Drives the real backend on a WARP D3D12 swap chain: colour-space refresh across SDR, scRGB, HDR10 PQ Full, Studio and an unsupported space; pixel-exact readback of three overlay routes through the offscreen composite (`VerifyRoutePixels`, `:50-129`); five draw-and-present frames; one `RenderOverlayOnly` reused by two `SubmitPreparedOverlay` calls with the draw callback still running once; a same-size rebind reusing the existing GPU target chain; a buffer-count change not treated as a description mismatch; a queue switch; the game resizing the swap chain while the backend is bound; a size change reported as `swapChainChanged` with no submit; recreation of the swap chain on the same window; and a simulated GPU-init failure leaving the frame unsubmitted but the session alive. This is the back-buffer-lifetime and rebind invariant under test. |
| `TestTextLayout` (`tests/unit_tests/test_text_layout.cpp:74-273`) | Metrics for one line, paragraph splitting with line lengths that include the newline, wrapping at a maximum width, overflow when wrapping is off, centred line placement, centred paragraph placement, hit testing a point and a range, empty text producing no lines, and per-character fallback to a second face. |
| `TestGfxSurface` (`tests/unit_tests/test_gfx_surface.cpp:76-218`) | The drawing target folds to the expected instances: one rect instance for a solid fill, transform applied at record time, nested clips intersected and cleared when the stack empties, layer opacity multiplied into alpha, a gradient producing kind 5 with the vertical axis flag, a bitmap registering into the UI atlas as kind 6 with UVs and no second upload on a repeat draw, and text producing kind 4 instances that carry the active clip and grow under a scale transform. |

Not covered by any test: the native HUD submit itself. `PresentBackend::SubmitNativeHud` has no test caller, because it needs a live compact overlay, a loaded font and the API table. The DirectComposition HUD frame path is covered only through the swap-chain and draw calls that `TestNativeComposition` exercises.

## What mods see

Nothing on this page changes the mod-facing API. A command layer submits through `submit_draw_commands` and the host decides which sink consumes the batch. A present layer receives a borrowed swap chain and a direct D3D12 queue, and must release back-buffer references when `before_resize` is set (`wiki/Overlays.md:66`). The Direct2D target and the DirectWrite factory in `CrimsonOverlayRenderContext` are reserved legacy slots that are null on a command layer (`wiki/Overlays.md:320-333`). Font metadata comes from `get_font_info`, not from a shared DirectWrite collection (`wiki/Fonts.md:72`). Native rendering does not hand mods GPU access, and a mod that draws through the command API renders the same on both paths because both consume the same command kinds.

## Not yet true

- The Direct2D and DirectWrite link is still present in the host: the import libraries are linked at `CMakeLists.txt:173-174`, and the counted source surface is 1036 non-comment lines across 32 files, led by the widget drawing, the theme, the asset decode and the chart.
- The menu body has not been ported. `cmm_ui_widgets.cpp` and `cmm_ui_controller.cpp` still draw through `ID2D1RenderTarget` and `IDWriteTextLayout`.
- The theme text decoration, the radial menu, dialogs, toasts, the font preview and the chart all still draw through Direct2D.
- `cmm::gfx::Surface` is tested but unused by the host. No host module includes it, so the "drawing target the host is moving onto" is not yet a host drawing target.
- The mod draw-command API reaches the native path only while the native HUD submit has its sink installed. A command layer on a menu frame still resolves to Direct2D (`src/api/cmm_api_v1.cpp:432-434`).
- Native instances never render in HDR10 PQ. The HUD-only shortcut requires a colour mode below 1.5, so the PQ decode and re-encode path only ever composites the Direct2D overlay (`src/overlay/hook/cmm_present_compositor.cpp:1642`).
- HDR white level on Proton is unmeasured. There is no captured nits value, no comparison of the `white / 80` scaling against a reference display, and no test that runs the compositor in scRGB or PQ mode on Proton.
- Proton frame cost is unmeasured. The staging readback path exists because shared textures can fail there, but no timing of the two full-surface copies or the per-frame row copy is recorded in the repository.
- No test drives `SubmitNativeHud`, so the end-to-end native frame path is covered only by its parts: the draw-call tests above, and the swap-chain and lifetime test.
