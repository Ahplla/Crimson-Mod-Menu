# Overlay Layers

Overlay layers draw mod content over the game scene. They can remain active while the settings menu is closed. The settings menu appears above mod layers.

## Which backend draws my layer?

Crimson Mod Menu automatically presents registered layers through the backend selected for the running game. Existing mods keep the same registration, callback and binary. Use the Direct2D target supplied in each render callback for both Present and DirectComposition. Treat the target as borrowed for that callback. The player setting applies to the host menu and its registered layers. Overlays rendered independently by other applications use their own settings.

A diagnostic panel can optionally report the current backend by calling get_overlay_backend on the negotiated CrimsonModMenuApiV1 table. It takes no parameters and returns a value that the caller owns. It can be queried from any thread while the host is loaded. A saved renderer change takes effect after the next game restart.

| Result | Meaning |
| --- | --- |
| CRIMSON_OVERLAY_BACKEND_UNKNOWN | The host has yet to select a backend or has released it. A later query can report the selection. |
| CRIMSON_OVERLAY_BACKEND_PRESENT | The host composites registered layers at presentation. |
| CRIMSON_OVERLAY_BACKEND_DIRECT_COMPOSITION | The host presents registered layers through DirectComposition. |

Use these helpers to show a backend label after mod initialization. Drawing can continue with the callback target whenever the backend is unknown or the query is unavailable.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const char* OverlayBackendLabel(const crimson::App& app) {
    switch (app.Client().GetOverlayBackend()) {
        case CRIMSON_OVERLAY_BACKEND_PRESENT: return "Present";
        case CRIMSON_OVERLAY_BACKEND_DIRECT_COMPOSITION: return "DirectComposition";
        default: return "Unknown";
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
const char* OverlayBackendLabel(const crimson::Client&) {
    return "Unavailable";
}
```

#### C API

```c
static const char* OverlayBackendLabel(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, get_overlay_backend)) return "Unavailable";
    switch (api->get_overlay_backend()) {
        case CRIMSON_OVERLAY_BACKEND_PRESENT: return "Present";
        case CRIMSON_OVERLAY_BACKEND_DIRECT_COMPOSITION: return "DirectComposition";
        default: return "Unknown";
    }
}
```

<!-- sdk-tabs:end -->

## Creating & updating overlay layers

set_overlay_layer takes mod_id, layer_id, and layer, a pointer to CrimsonOverlayLayer. The owner must be registered. A result of 1 means the request succeeded; 0 indicates an invalid request or an unavailable target. Passing a null layer removes the named layer.

| CrimsonOverlayLayer field | Meaning |
| --- | --- |
| fields | Bitmask specifying the fields supplied by this request |
| display_name | Label shown in overlay settings; a null pointer uses layer_id |
| on_render | CrimsonModOverlayRenderFn callback |
| user_data | Persistent callback state |
| z_order | Signed drawing order |
| enabled | Positive to draw, zero to disable |

| Field mask constant | Value | Fields changed |
| --- | --- | --- |
| CRIMSON_OVERLAY_CONTENT | 1 | display_name, on_render, user_data |
| CRIMSON_OVERLAY_ORDER | 2 | z_order |
| CRIMSON_OVERLAY_ENABLED | 4 | enabled |
| CRIMSON_OVERLAY_ALL | 7 | All fields |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Register a HUD overlay layer and toggle or remove it safely at runtime.
void SetupHudOverlay(crimson::App& app) {
    app.SetOverlay(
        "hud_clock",
        "Session HUD",
        [&app](const CrimsonOverlayRenderContext& ctx) {
            app.Client().DrawOverlayText(
                ctx.d2d1_render_target,
                "HUD Active",
                36.0f, 36.0f, 260.0f, 40.0f);
        },
        10,
        true);

    // Toggle visibility later, or remove the layer before shutdown
    app.SetOverlayEnabled("hud_clock", true);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static void RenderLegacyHud(const CrimsonOverlayRenderContext* ctx, void* user) {
    auto* client = static_cast<crimson::Client*>(user);
    if (ctx && client) {
        client->DrawOverlayText(ctx->d2d1_render_target, "HUD Active", 36.0f, 36.0f, 260.0f, 40.0f);
    }
}

void RegisterLegacyOverlay(crimson::Mod& mod, crimson::Client& client, bool enabled) {
    CrimsonOverlayLayer layer{};
    layer.fields = CRIMSON_OVERLAY_ALL;
    layer.display_name = "Session HUD";
    layer.on_render = &RenderLegacyHud;
    layer.user_data = &client;
    layer.z_order = 10;
    layer.enabled = enabled ? 1 : 0;
    mod.SetOverlay("hud_clock", &layer);
}
```

#### C API

```c
static void RenderHudC(const char* layer_id, const CrimsonOverlayRenderContext* ctx, void* user_data) {
    const CrimsonModMenuApiV1* api = (const CrimsonModMenuApiV1*)user_data;
    (void)layer_id;
    if (ctx && api && CRIMSON_API_HAS(*api, draw_text_utf8)) {
        api->draw_text_utf8(ctx->d2d1_render_target, "HUD Active", 36.0f, 36.0f, 260.0f, 40.0f, NULL);
    }
}

void SetupHudOverlayC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, set_overlay_layer)) return;
    CrimsonOverlayLayer layer = {0};
    layer.fields = CRIMSON_OVERLAY_ALL;
    layer.display_name = "Session HUD";
    layer.on_render = RenderHudC;
    layer.user_data = (void*)api;
    layer.z_order = 10;
    layer.enabled = 1;
    api->set_overlay_layer("com.example.hud", "hud_clock", &layer);
}
```

<!-- sdk-tabs:end -->

## Render callback

CrimsonModOverlayRenderFn receives layer_id, ctx, and user_data. Draw during this callback using the supplied target and keep expensive work prepared ahead of rendering.

| CrimsonOverlayRenderContext field | Meaning |
| --- | --- |
| d2d1_render_target | Borrowed ID2D1RenderTarget for this frame |
| dwrite_factory | Borrowed IDWriteFactory |
| width, height | Screen dimensions in pixels |
| menu_open | 1 while the settings menu is open |
| hdr_mode | 0 for SDR, 1 for scRGB, 2 for HDR10 PQ |
| paper_white_nits | Reference white luminance for HDR presentation |
| font_collection | Borrowed game IDWriteFontCollection when available |
| font_family_name | Recommended game font family for the current language |

Overlay dimensions use screen pixels, whereas custom menu pages use virtual coordinates documented in [Pages](Pages.md).

## Frame identity & timing

The host advances frame_index for each presented frame and captures present_qpc immediately before Present. get_overlay_frame_info lets a layer align its drawing to game content on that exact frame or compute frame rates cleanly.

| CrimsonOverlayFrameInfo field | Meaning |
| --- | --- |
| struct_size | Set to sizeof(CrimsonOverlayFrameInfo) before the call |
| frame_index | Monotonic presented frame index |
| present_qpc | Performance counter read before this frame's Present call |
| qpc_frequency | Clock frequency for converting counter deltas into seconds |
| frame_seconds | Interval since previous Present, zero when unavailable |
| frames_per_interval | How many times one real frame is displayed, so 1 means no generated frames |
| flags | CRIMSON_OVERLAY_FRAME_FLAG_FRAME_GENERATION is set while generated frames are being composited |

The last two fields sit at the end of the structure, so they are written only when the caller passes a struct_size
that covers them. A caller compiled against the shorter structure keeps working and simply cannot read them.

A frame generation layer presents the same game frame more than once: one real frame followed by the frames it
generates in between. frames_per_interval reports how often the real swap chain presented between two
application presents, which is exactly that count, and the flag reports whether those generated frames carry the
overlay. A layer that draws world markers uses both to decide how much it should lag its camera: with a count of
1 nothing is generated and no compensation is needed, while a count above 1 means the drawn markers are repeated
on frames whose camera sits between the two real frames, so a camera halfway between the last and the current
frame keeps the error around half a frame instead of a whole one.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Read presented frame index and interval inside an overlay render callback.
void LogFrameTiming(crimson::App& app) {
    CrimsonOverlayFrameInfo info{};
    if (app.Client().GetOverlayFrameInfo(info)) {
        const float fps = info.frame_seconds > 0.0f ? (1.0f / info.frame_seconds) : 0.0f;
        (void)fps;
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void LogFrameTimingLegacy(crimson::Client& client) {
    CrimsonOverlayFrameInfo info{};
    if (client.GetOverlayFrameInfo(info)) {
        const uint64_t frame = info.frame_index;
        (void)frame;
    }
}
```

#### C API

```c
void LogFrameTimingC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, get_overlay_frame_info)) return;
    CrimsonOverlayFrameInfo info = {0};
    info.struct_size = sizeof(info);
    if (api->get_overlay_frame_info(&info)) {
        (void)info.frame_index;
    }
}
```

<!-- sdk-tabs:end -->

## Querying layer state

overlay_state accepts mod_id and layer_id and returns 0 for an absent layer, 1 for a disabled layer, or 2 for an enabled layer. Players can toggle layer visibility and order directly from the host overlay settings, so polling overlay_state lets worker loops skip preparation while disabled.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Skip expensive HUD work while the player has disabled the layer in overlay settings.
bool ShouldPrepareHud(crimson::App& app) {
    return app.Client().OverlayState("com.example.hud", "hud_clock") == 2;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool ShouldPrepareHudLegacy(crimson::Client& client) {
    return client.OverlayState("com.example.hud", "hud_clock") == 2;
}
```

#### C API

```c
int ShouldPrepareHudC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, overlay_state)) return 0;
    return api->overlay_state("com.example.hud", "hud_clock") == 2;
}
```

<!-- sdk-tabs:end -->

## Lifetime

Keep the render callback and user_data alive while the layer is registered and during an active draw. In the Latest C++ SDK, App::Stop drains active callbacks and unregisters owned layers cleanly. With the Legacy C++ SDK or C API, remove the layer and finish active callbacks before releasing state.

set_overlay_layer_owned improves on that rule for reference counted state. It accepts CrimsonOverlayLayer together with a CrimsonCallbackLifetime holding retain and release functions. The host takes one reference before accepting the layer and returns it after the last frame snapshot or queued callback that still refers to the state has finished, so replacement, removal and shutdown never leave a draw reading freed memory. Both functions must be thread safe, and the caller keeps its own reference until the call returns.

```c
static void RetainLayerState(void* user_data) {
    LayerState* state = (LayerState*)user_data;
    atomic_fetch_add(&state->references, 1);
}

static void ReleaseLayerState(void* user_data) {
    LayerState* state = (LayerState*)user_data;
    if (atomic_fetch_sub(&state->references, 1) == 1) FreeLayerState(state);
}

int InstallOwnedHudLayer(const CrimsonModMenuApiV1* api, LayerState* state) {
    if (!api || !CRIMSON_API_HAS(*api, set_overlay_layer_owned)) return 0;
    CrimsonOverlayLayer layer = {0};
    layer.fields = CRIMSON_OVERLAY_CONTENT | CRIMSON_OVERLAY_ORDER;
    layer.display_name = "HUD Clock";
    layer.on_render = RenderHud;
    layer.user_data = state;
    layer.z_order = 10;
    CrimsonCallbackLifetime lifetime = { RetainLayerState, ReleaseLayerState };
    return api->set_overlay_layer_owned("com.example.hud", "hud_clock", &layer, &lifetime);
}
```

After the call returns, the caller may drop its own reference at any time; the host keeps the state alive as long as its snapshots need it. A failed call takes no reference, so the state is still the caller's to release.
