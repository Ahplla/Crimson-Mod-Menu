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

## Device depth for occlusion

Registered layers are composited on top of the finished frame and carry no depth buffer, so a layer that draws
world markers cannot tell by itself whether a marker stands in front of or behind a wall. A mod can ask the host
to capture the depth buffer of the game's own frames and then sample that depth under any screen position.

Capture is off by default and nothing about it runs until a mod asks for it. Its rules:

| Call | Behaviour |
| --- | --- |
| request_frame_depth(mod_id, 1) | Requests capture for that mod. Returns 1 when the host accepted and 0 when it cannot capture in this game. |
| request_frame_depth(mod_id, 0) | Withdraws the request. Capture stops once no mod holds one. Unregistering or disabling a mod withdraws automatically. |
| get_frame_depth_info(mod_id, out) | Fills width, height, captures and valid. Returns 0 when that mod never requested capture. |
| sample_frame_depth(pixel_x, pixel_y) | Returns the raw device depth in 0 to 1 for one pixel of the presented buffer, or a negative value when it is unavailable. |

| CrimsonFrameDepthInfo field | Meaning |
| --- | --- |
| struct_size | Set to sizeof(CrimsonFrameDepthInfo) before the call |
| width, height | Size of the captured depth image, matching the game's back buffer |
| captures | Number of completed captures, usable to tell whether fresh data arrived |
| valid | 1 while the sampled data belongs to a completed capture, 0 while a copy is still in flight |

A copy takes at most one capture every 100 ms, so valid flickers to 0 briefly at most ten times a second. Sampling
costs one array read per pixel and can be done for every marker the layer draws. The host only captures when the
game exposes a depth target it recognises; when it does not, request_frame_depth returns 0 and sampling keeps
returning a negative value, so a layer has to fall back to drawing without occlusion.

Depth arrives as the raw device value. Whatever the mod does with it stays its own decision: a reversed-Z
projection turns a depth into metres by dividing the game's near plane by it, a standard projection needs both
the near and far planes, and how far in front of a marker something must be before the marker counts as hidden is
a tolerance the mod picks. Request capture when the player enables your occlusion setting, withdraw it when the
setting is turned off, and treat a negative sample as "no data" rather than as "visible".

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Hide a marker when a closer surface sits in front of it.
struct OcclusionState {
    bool requested = false;
    float near_plane = 0.1f;
    float tolerance = 0.5f;
};

bool UpdateOcclusion(crimson::App& app, OcclusionState& state, bool enabled) {
    // Requesting and releasing happen only on a change, never per frame.
    if (enabled != state.requested) {
        if (!app.RequestFrameDepth(enabled)) return false;
        state.requested = enabled;
    }
    return enabled;
}

bool MarkerIsHidden(crimson::App& app, const OcclusionState& state, float screen_x, float screen_y,
                    float marker_distance) {
    if (!state.requested) return false;
    CrimsonFrameDepthInfo info{};
    if (!app.GetFrameDepthInfo(info) || !info.valid) return false;
    const float depth = app.SampleFrameDepth(screen_x, screen_y);
    if (depth <= 0.0f) return false;
    return (state.near_plane / depth) + state.tolerance < marker_distance;
}

// Release the request during shutdown, before the mod unregisters.
void ReleaseOcclusion(crimson::App& app, OcclusionState& state) {
    if (!state.requested) return;
    app.RequestFrameDepth(false);
    state.requested = false;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// The same calls through the negotiated table.
bool MarkerIsHiddenLegacy(crimson::Client& client, const char* mod_id, float screen_x, float screen_y,
                          float marker_distance) {
    const CrimsonModMenuApiV1* api = client.Api();
    if (!api || !CRIMSON_API_HAS(*api, sample_frame_depth)) return false;
    CrimsonFrameDepthInfo info = {0};
    info.struct_size = sizeof(info);
    if (!api->get_frame_depth_info(mod_id, &info) || !info.valid) return false;
    const float depth = api->sample_frame_depth(screen_x, screen_y);
    return depth > 0.0f && (0.1f / depth) + 0.5f < marker_distance;
}
```

#### C API

```c
int MarkerIsHiddenC(const CrimsonModMenuApiV1* api, const char* mod_id, float screen_x, float screen_y,
                    float marker_distance) {
    if (!api || !CRIMSON_API_HAS(*api, sample_frame_depth)) return 0;
    CrimsonFrameDepthInfo info = {0};
    info.struct_size = sizeof(info);
    if (!api->get_frame_depth_info(mod_id, &info) || !info.valid) return 0;
    const float depth = api->sample_frame_depth(screen_x, screen_y);
    if (depth <= 0.0f) return 0;
    return (0.1f / depth) + 0.5f < marker_distance;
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
