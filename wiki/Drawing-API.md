# Drawing API

Crimson Mod Menu exposes the same drawing command entry through the version 1 API table. The C++ SDK records a batch with crimson::DrawList and submits it with Flush. The host copies the command array and nested data before submission returns. Keep borrowed arrays, strings, images, and style data alive until that call completes.

Check that submit_draw_commands is available before using it, and always check the return value. A rejected batch is not partially submitted. Keep a simple fallback for optional effects so the mod remains usable on a renderer that does not implement them.

## Drawing operations

| Group | Available operation | Notes |
| --- | --- | --- |
| Text | Text with UTF-8 or wide text, MeasureText, Editor | Text uses the game language font selection when custom_font_family is null. Editor handles interactive text input and returns edited text through its callback. |
| Lines | Line, Polyline, Bezier, Arc | Bezier curves are flattened into path points. |
| Shapes | Rect, rounded Rect, Ellipse, Circle, Triangle, Quad, Polygon | Paint stroke width selects fill or outline where applicable. |
| Paths | MoveTo, LineTo, quadratic and cubic curves, ArcTo, Close, Fill, Stroke | PathBuilder owns its point copy through submission. |
| Images | BGRA Image, cropped Image, rounded Image | The command API accepts caller-owned BGRA pixels and copies them synchronously. |
| Mesh | Indexed triangles with vertex color and UV through Surface::Mesh | This is a CPU Surface operation. The GPU command batch currently accepts untextured mesh triangles only when represented as polygon commands. |
| State | Clip, Transform, Opacity, Layer | StateScope restores the matching state when it leaves scope. Support depends on the rendering route described below. |
| Submission | Flush | Flush submits the full batch atomically, then clears its recorded commands whether the host accepts or rejects it. |

## Paint, gradients, and blending

The C command structure carries paint values for blend mode and gradient parameters. A two-stop axis gradient is supported by the Surface drawing route and GPU batch. Radial and conic gradients and clamp, repeat, or mirror tiling are implemented by the GPU batch. Normal, Multiply, Screen, Add, DstOut, DstIn, and SrcIn blend values are applied by the GPU command consumer. The CPU Surface helper also implements Porter-Duff modes including Clear, Src, Dst, SrcOver, DstOver, SrcOut, SrcAtop, DstAtop, and Xor.

The C++ DrawList helpers currently provide a two-color linear gradient rectangle and basic shape paint. They do not yet expose every C paint field through a fluent style builder. Use C API commands when a mod needs a paint option not exposed by its SDK version, and check host acceptance. Do not assume the CPU Surface implementation means a command batch uses that CPU behavior.

## Layers and filters

Layer bounds clip their contents. On the Surface callback route, layer opacity multiplies each later primitive's alpha; it does not render the contents to an isolated group. Overlapping primitives therefore do not behave like a single composited layer. The direct GPU command route rejects layer and state commands that it cannot implement.

The API defines filter descriptors for blur, drop shadow, tint, noise, and color matrix. The current command consumer rejects filtered layers, so these filters have no host-rendered effect yet. The C++ SDK exposes filter builders to describe them, but a descriptor is not proof that the active renderer supports it. Check Flush and provide a fallback.

## Game backdrop and offscreen surfaces

Game-frame layer requests are rejected by current hosts because the renderer does not provide a usable game-frame sampler to the drawing API. Present callback access to a swap chain does not enable backdrop sampling for a command batch. No renderer currently provides named offscreen surfaces, sampling a saved layer as an image, or pixel readback through this API. The corresponding command kinds are reserved and rejected.

The C++ Surface helper is a caller-owned CPU pixel buffer. It supports BGRA image submission, mesh rasterization, gradients, tiling, compositing, Gaussian blur, backdrop blur when the caller supplies a background Surface, drop shadow, and color matrix. These are CPU operations on data already owned by the mod; they do not read the game frame or create a host GPU render target. Prepare expensive results outside a per-frame callback.

## Scope and route support

| Feature | Surface callback | Direct GPU command batch |
| --- | --- | --- |
| Basic shapes, text, paths, and images | Supported | Supported for implemented command kinds |
| Clip | Supported | Supported |
| Transform | Supported | Rejected |
| Opacity | Per-primitive alpha | Rejected |
| Layer bounds and opacity | Bounds clip and per-primitive alpha | Rejected |
| Layer filters | Rejected | Rejected |
| Game frame sampling | Rejected | Rejected |
| Named offscreen surface and readback | Rejected | Rejected |

The selected renderer can affect callback availability. DirectComposition supports command callbacks, while the native Present callback and game-frame sampling are unavailable there. A successful layer registration does not guarantee support for every command or effect.

## Safe submission example

```cpp
bool DrawStatus(crimson::DrawList& list, const CrimsonModMenuApiV1& api,
                const char* status, CrimsonColorRGBA accent) {
    list.Rect({24.0f, 24.0f}, {300.0f, 88.0f},
              crimson::Paint{accent, 0.0f}, 8.0f);
    list.Text({36.0f, 40.0f}, {280.0f, 72.0f}, status);

    if (!CRIMSON_API_HAS(api, submit_draw_commands)) {
        list.Clear();
        return false;
    }
    return list.Flush(api);
}
```

The mod owns its callback state and configuration. Load configuration during initialization, update state from callbacks on the documented thread, save configuration through the selected persistence service, and stop callbacks before releasing their user data during unload. Do not keep command pointers or borrowed image memory after Flush returns. For thread, callback lifetime, ABI validation, and resource ownership guidance, see [Safety](Safety.md) and [Overlays](Overlays.md).
