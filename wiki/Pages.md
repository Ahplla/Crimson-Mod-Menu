# Custom Pages and Rows

Custom pages provide a complete interactive view. Custom rows place mod drawing inside a settings list. Both receive CrimsonCustomRenderContext and use the host's virtual 1920 by 1080 coordinate system.

## open_custom_page

| Parameter | Meaning |
| --- | --- |
| mod_id | Registered owner |
| page_id | Stable page identity |
| callbacks | CrimsonModCustomPageCallbacks descriptor |
| user_data | State passed to the page callbacks |

The operation returns 1 when accepted and 0 otherwise. A registered mod can open a page directly. When the menu is closed, the request opens the menu on a following frame. The active page is presented within the menu's navigation and input context.

close_custom_page takes mod_id and returns 1 when it closes the matching active page. Use your own mod_id for ordinary cleanup.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Open a custom full page with automatic callback exception containment and close handling.
void OpenInspectorPage(crimson::App& app) {
    app.OpenPage(
        "inspector_page",
        [&app](const CrimsonCustomRenderContext& ctx) {
            app.Client().Text("Press Back to return",
                ctx.left + 24.0f, ctx.top + 24.0f,
                380.0f, 36.0f);
        },
        [&app](const CrimsonCustomInputEvent& ev) {
            if (ev.kind == CRIMSON_INPUT_ACTION && ev.action == CRIMSON_NAV_BACK) {
                app.ClosePage();
                return true;
            }
            return false;
        });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static int OnLegacyPageInput(const CrimsonCustomInputEvent* ev, void* user) {
    auto* mod = static_cast<crimson::Mod*>(user);
    if (ev && ev->kind == CRIMSON_INPUT_ACTION && ev->action == CRIMSON_NAV_BACK && mod) {
        mod->ClosePage();
        return 1;
    }
    return 0;
}

bool OpenInspectorPageLegacy(crimson::Mod& mod, CrimsonModCustomPageCallbacks callbacks) {
    callbacks.on_input = &OnLegacyPageInput;
    return mod.OpenPage("inspector_page", callbacks, &mod);
}
```

#### C API

```c
static int OnPageInputC(const CrimsonCustomInputEvent* ev, void* user) {
    const CrimsonModMenuApiV1* api = (const CrimsonModMenuApiV1*)user;
    if (ev && ev->kind == CRIMSON_INPUT_ACTION && ev->action == CRIMSON_NAV_BACK && api && api->close_custom_page) {
        api->close_custom_page("com.example.preview");
        return 1;
    }
    return 0;
}

int OpenInspectorPageC(const CrimsonModMenuApiV1* api, CrimsonModCustomPageCallbacks cb) {
    if (!api || !CRIMSON_API_HAS(*api, open_custom_page)) return 0;
    cb.on_input = OnPageInputC;
    return api->open_custom_page("com.example.preview", "inspector_page", &cb, (void*)api);
}
```

<!-- sdk-tabs:end -->

## Page callbacks & render context

| Member | Arguments before user_data | Purpose |
| --- | --- | --- |
| on_enter | page_id | Initialize interactive page state on entry |
| on_render | page_id, ctx | Draw the page each frame |
| on_input | page_id, ev | Return positive when consuming the event, or 0 for host handling |
| on_exit | page_id | Release page state on exit |

| CrimsonCustomRenderContext field | Meaning |
| --- | --- |
| d2d1_render_target | Reserved legacy field. Always null; drawing uses command submission |
| dwrite_factory | Reserved legacy field. Always null; use MeasureText for host text metrics |
| left, top, right, bottom | Available draw region in virtual coordinates |
| mouse_x, mouse_y | Mouse position in the same coordinate space |
| focused | Positive when focused |
| hovered | Positive when hovered |
| input_device | 0 for keyboard and mouse, 1 for gamepad |
| lang_code | Active language code |

Derive layout from the provided region each frame. The available region can change when the virtual keyboard opens. Keep drawing inside those bounds and restore any render state your drawing changes. Submit text, shapes and images with [drawing commands](Overlays.md#submitting-commands) inside the callback, and keep borrowed inputs alive until submission returns.

## Custom rows

Expose a CRIMSON_CONTROL_CUSTOM_ROW item with constraints.custom_height. Supply custom row enter, exit, render, and input callbacks. Set read_only to 1 for a display-only row, or 0 for an interactive focusable row.

An interactive selected row receives normalized Up, Down, Left, Right, Activate, Back and Reset actions before ordinary list navigation. Return nonzero to consume an action and zero to allow host handling.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Register an interactive inline custom row with per-row render and input handlers.
void AddInteractiveRow(crimson::App::SectionBuilder& sec, int& cursor) {
    sec.CustomRow("MiniSelector", "Interactive Selector", 84.0f, true)
       .Description("Draws a custom inline selector inside the settings list.")
       .OnRender([](const CrimsonCustomRenderContext& ctx) {
           (void)ctx;
       })
       .OnInput([&cursor](const CrimsonCustomInputEvent& ev) {
           if (ev.kind == CRIMSON_INPUT_ACTION && ev.action == CRIMSON_NAV_RIGHT) {
               ++cursor;
               return true;
           }
           return false;
       });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeInteractiveRowLegacy() {
    return crimson::CustomRow(
        "MiniSelector",
        "Interactive Selector",
        84.0f,
        "Draws a custom inline selector inside the settings list.",
        true);
}
```

#### C API

```c
CrimsonModSettingItem MakeInteractiveRowC(void) {
    CrimsonModSettingItem item = {0};
    item.key = "MiniSelector";
    item.title = "Interactive Selector";
    item.description = "Draws a custom inline selector inside the settings list.";
    item.control_type = CRIMSON_CONTROL_CUSTOM_ROW;
    item.constraints.custom_height = 84.0f;
    item.read_only = 0; // Set to 0 so enter, render, input, and exit callbacks run
    return item;
}
```

<!-- sdk-tabs:end -->

## Input events

CrimsonCustomInputEvent identifies its payload through kind. action contains a normalized navigation value for CRIMSON_INPUT_ACTION.

| Kind | Value | Relevant payload |
| --- | --- | --- |
| CRIMSON_INPUT_ACTION | 0 | action |
| CRIMSON_INPUT_KEY_DOWN | 1 | key_code |
| CRIMSON_INPUT_KEY_UP | 2 | key_code |
| CRIMSON_INPUT_CHAR | 3 | char_code |
| CRIMSON_INPUT_MOUSE_MOVE | 4 | mouse_x, mouse_y |
| CRIMSON_INPUT_MOUSE_DOWN | 5 | mouse_button, mouse_x, mouse_y |
| CRIMSON_INPUT_MOUSE_UP | 6 | mouse_button, mouse_x, mouse_y |
| CRIMSON_INPUT_MOUSE_WHEEL | 7 | wheel_delta, mouse_x, mouse_y |
| CRIMSON_INPUT_GAMEPAD_BUTTON | 8 | key_code |
| CRIMSON_INPUT_GAMEPAD_AXIS | 9 | axis_lx, axis_ly |

| Navigation value | Numeric value | Meaning |
| --- | --- | --- |
| CRIMSON_NAV_NONE | 0 | Unspecified action |
| CRIMSON_NAV_UP | 1 | Move up |
| CRIMSON_NAV_DOWN | 2 | Move down |
| CRIMSON_NAV_LEFT | 3 | Move left |
| CRIMSON_NAV_RIGHT | 4 | Move right |
| CRIMSON_NAV_ACTIVATE | 5 | Confirm or activate |
| CRIMSON_NAV_BACK | 6 | Return |
| CRIMSON_NAV_RESET | 7 | Restore defaults |
| CRIMSON_NAV_SAVE | 8 | Save |
| CRIMSON_NAV_PREV_TAB | 9 | Previous tab |
| CRIMSON_NAV_NEXT_TAB | 10 | Next tab |

## Visible settings

get_visible_items reports currently visible rows in virtual 1080p coordinates along with focus and hover state. Query the count first or use App::GetVisibleItems in the Latest C++ SDK.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Query visible settings rows and their virtual 1080p bounds.
void InspectVisibleRows(crimson::App& app) {
    const std::vector<CrimsonVisibleItemInfo> visible = app.GetVisibleItems();
    for (const auto& row : visible) {
        if (row.is_focused) {
            // row.tab_key, row.item_key, row.top, and row.bottom are ready to use
        }
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void InspectVisibleRowsLegacy(crimson::Mod& mod) {
    uint32_t total = 0;
    if (!mod.GetVisibleItems(nullptr, 0, &total) || total == 0) return;
    std::vector<CrimsonVisibleItemInfo> items(total);
    mod.GetVisibleItems(items.data(), total, &total);
}
```

#### C API

```c
void InspectVisibleRowsC(const CrimsonModMenuApiV1* api, CrimsonVisibleItemInfo* buf, uint32_t cap) {
    if (!api || !CRIMSON_API_HAS(*api, get_visible_items)) return;
    uint32_t total = 0;
    if (api->get_visible_items("com.example.preview", buf, cap, &total)) {
        (void)total;
    }
}
```

<!-- sdk-tabs:end -->

## Third level pages with menu controls

Register a tab with the rows the page needs, including any text fields and standalone buttons. Pass its key to open_custom_page_ex with CRIMSON_PAGE_HOST_CONTROLS. Set the options size and leave the custom callbacks empty. Crimson Mod Menu renders the registered rows, loads their content on demand and routes input through its usual controls. The flag is mutually exclusive with CRIMSON_PAGE_TRANSPARENT.

OpenControlsPage in the C++ App wrapper builds these options. A return of zero means the request was rejected. A return of one means it was accepted for rendering. The tab must still be available when the page opens. Back restores the previous menu page or returns to gameplay if the menu was closed when the request started. Use a managed tab for transient text such as unsent comments that should stay out of the settings store.

The optional set_item_function_icon operation gives a registered row a CrimsonFunctionIcon from the shared menu atlas. Check it with CRIMSON_API_HAS. Passing CRIMSON_FUNCTION_ICON_NONE removes the icon. The C++ App method is SetItemFunctionIcon. Other row actions and sounds keep their regular settings behavior.

## Transparent third level pages

open_custom_page_ex accepts CrimsonCustomPageOptions with CRIMSON_PAGE_TRANSPARENT to remove the menu's full-screen background and page sheet so the game scene remains visible behind undrawn areas. Navigation, text editors, and dialogs keep working.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Open a transparent third-level page by passing true as the transparent flag.
void OpenHudPreviewPage(crimson::App& app) {
    app.OpenPage(
        "hud_preview",
        [](const CrimsonCustomRenderContext& ctx) {
            // Game scene remains visible behind undrawn areas
            (void)ctx;
        },
        [&app](const CrimsonCustomInputEvent& ev) {
            if (ev.kind == CRIMSON_INPUT_ACTION && ev.action == CRIMSON_NAV_BACK) {
                app.ClosePage();
                return true;
            }
            return false;
        },
        {},
        {},
        true);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool OpenTransparentPageLegacy(crimson::Mod& mod,
                               const CrimsonModCustomPageCallbacks& callbacks,
                               void* ownedPageState) {
    CrimsonCustomPageOptions options{};
    options.struct_size = sizeof(options);
    options.flags = CRIMSON_PAGE_TRANSPARENT;
    options.callbacks = callbacks;
    options.user_data = ownedPageState;
    return mod.OpenPage("hud_preview", options);
}
```

#### C API

```c
int OpenTransparentPageC(const CrimsonModMenuApiV1* api,
                         const CrimsonModCustomPageCallbacks* callbacks,
                         void* user_data) {
    if (!api || !CRIMSON_API_HAS(*api, open_custom_page_ex) || !callbacks) return 0;
    CrimsonCustomPageOptions opts = {0};
    opts.struct_size = sizeof(opts);
    opts.flags = CRIMSON_PAGE_TRANSPARENT;
    opts.callbacks = *callbacks;
    opts.user_data = user_data;
    return api->open_custom_page_ex("com.example.preview", "hud_preview", &opts);
}
```

<!-- sdk-tabs:end -->

Initialize page state before calling OpenPage, keep callback state alive through on_exit and unregister, restore borrowed rendering state before returning from on_render, and stop producers before releasing state.

open_custom_page_owned adds host managed page state lifetime. It accepts CrimsonCustomPageOptions together with a CrimsonCallbackLifetime holding thread safe retain and release functions. The host takes one reference while the page is accepted and returns it after on_exit ran and every render snapshot or queued callback that still refers to the page finished. A page replaced by a later open releases its state after its own on_exit completes, and a page closed by the player releases it once the close finished. Both callbacks run exactly once per accepted page, so reference counted state never leaks and never outlives its exit callback.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
int OpenOwnedPage(crimson::App& app, PageState* state) {
    const auto& api = app.Client().Api();
    if (!CRIMSON_API_HAS(api, open_custom_page_owned) || !state) return 0;
    CrimsonCustomPageOptions options{};
    options.struct_size = sizeof(options);
    options.callbacks.on_render = RenderPage;
    options.callbacks.on_exit = ExitPage;
    options.user_data = state;
    CrimsonCallbackLifetime lifetime{RetainPageState, ReleasePageState};
    return api.open_custom_page_owned("com.example.preview", "hud_preview", &options, &lifetime);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
int OpenOwnedPage(const crimson::Client& client, PageState* state) {
    const auto& api = client.Api();
    if (!CRIMSON_API_HAS(api, open_custom_page_owned) || !state) return 0;
    CrimsonCustomPageOptions options{};
    options.struct_size = sizeof(options);
    options.callbacks.on_render = RenderPage;
    options.callbacks.on_exit = ExitPage;
    options.user_data = state;
    CrimsonCallbackLifetime lifetime{RetainPageState, ReleasePageState};
    return api.open_custom_page_owned("com.example.preview", "hud_preview", &options, &lifetime);
}
```

#### C API

```c
int OpenOwnedPage(const CrimsonModMenuApiV1* api, PageState* state) {
    if (!api || !state || !CRIMSON_API_HAS(*api, open_custom_page_owned)) return 0;
    CrimsonCustomPageOptions options = {0};
    options.struct_size = sizeof(options);
    options.callbacks.on_render = RenderPage;
    options.callbacks.on_exit = ExitPage;
    options.user_data = state;
    CrimsonCallbackLifetime lifetime = {RetainPageState, ReleasePageState};
    return api->open_custom_page_owned("com.example.preview", "hud_preview", &options, &lifetime);
}
```

<!-- sdk-tabs:end -->

A refused call takes no reference, and the caller keeps ownership of the state.

## Custom settings tabs and mod entry pages

Mods can bind a custom canvas to an individual settings tab with set_tab_custom_page, or declare a third level custom page as the mod's entry view with set_mod_custom_page. Both share the CrimsonModMenuApiV1 function table and retain full compatibility with registration API v1 and API v1.

When set_tab_custom_page is bound to a tab key, the top tab bar remains visible and interactive for switching tabs, while the content area below renders through the tab's callbacks. Passing null options restores the tab to a standard host settings list.

When set_mod_custom_page is bound, opening the mod from the mod list enters the third level custom page directly without showing an intermediate tab bar, and pressing Back returns straight to the mod list. Passing null options restores the standard two level settings view.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Bind a custom canvas to a settings tab and a direct custom entry page for the mod.
void ConfigureCustomPages(crimson::App& app) {
    app.SetTabCustomPage(
        "visuals",
        [&app](const CrimsonCustomRenderContext& ctx) {
            app.DrawControl("general", "EnableFeature", ctx.left + 20.0f, ctx.top + 20.0f, ctx.right - 20.0f, ctx.top + 73.0f);
        });

    app.SetModCustomPage(
        "mod_home",
        [&app](const CrimsonCustomRenderContext& ctx) {
            app.DrawControl("general", "EnableFeature", ctx.left + 20.0f, ctx.top + 20.0f, ctx.right - 20.0f, ctx.top + 73.0f);
        });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool ConfigureCustomPagesLegacy(crimson::Mod& mod, const CrimsonCustomPageOptions& tabOpts, const CrimsonCustomPageOptions& modOpts) {
    return mod.SetTabCustomPage("visuals", &tabOpts) && mod.SetModCustomPage("mod_home", &modOpts);
}
```

#### C API

```c
int ConfigureCustomPagesC(const CrimsonModMenuApiV1* api, const CrimsonCustomPageOptions* tabOpts, const CrimsonCustomPageOptions* modOpts) {
    if (!api || !CRIMSON_API_HAS(*api, set_tab_custom_page) || !CRIMSON_API_HAS(*api, set_mod_custom_page)) return 0;
    return api->set_tab_custom_page("com.example.preview", "visuals", tabOpts) &&
           api->set_mod_custom_page("com.example.preview", "mod_home", modOpts);
}
```

<!-- sdk-tabs:end -->

## Embedding native controls and theme palette

Inside on_render of a custom page, custom tab, or custom row, draw_control renders any registered setting item inside the given virtual 1920 by 1080 rectangle using Crimson Mod Menu's native control visuals and input handling. Registered defaults, localization, callbacks, and persistence continue to work automatically. Popups such as dropdown lists, file browsers, confirmation modals, multiline text editors, keybind capture, and tooltips render above the page without being clipped by the control rectangle.

Single-row controls including toggles, sliders, numbers, dropdowns, enum buttons, buttons, empty rows, reorder items, date, time, file and font pickers, keybinds, gamepad binds, single-line and multiline text, progress bars, status badges, and color headers are supported directly. Multi-row expandable sub-items (multi-select option lists and color channel sub-rows) and tables require a standard host list or CRIMSON_PAGE_HOST_CONTROLS.

| Parameter | Meaning |
| --- | --- |
| mod_id | Registered mod identifier |
| tab_key | Tab key owning the registered item (tab content is loaded lazily if needed) |
| item_key | Setting item key |
| left, top, right, bottom | Control bounds in virtual 1920 by 1080 coordinates |
| options | Optional CrimsonControlDrawOptions pointer, or null for defaults |

CrimsonControlDrawOptions fields:

| Field | Type | Meaning |
| --- | --- | --- |
| struct_size | uint32_t | Caller must set sizeof(CrimsonControlDrawOptions) |
| flags | uint32_t | Bitmask of CrimsonControlDrawFlags |
| label_ratio | float | Optional ratio of left title width to total rectangle width (0 uses host default) |

CrimsonControlDrawFlags values:

| Flag | Value | Meaning |
| --- | --- | --- |
| CRIMSON_CONTROL_DRAW_DEFAULT | 0 | Draw native row plate, title, and right-side control |
| CRIMSON_CONTROL_DRAW_NO_BACKGROUND | 1 | Omit the row background plate (for mod-drawn cards) |
| CRIMSON_CONTROL_DRAW_CONTROL_ONLY | 2 | Omit left title and expand or center the control body inside the rectangle |
| CRIMSON_CONTROL_DRAW_VISUAL_ONLY | 4 | Draw appearance only without registering hit bounds or capturing input |

draw_control returns a bitmask of CrimsonControlDrawState flags:

| Flag | Meaning |
| --- | --- |
| CRIMSON_CONTROL_STATE_HOVERED | Pointer is inside the control rectangle |
| CRIMSON_CONTROL_STATE_FOCUSED | Control holds shared host focus |
| CRIMSON_CONTROL_STATE_CHANGED | Value changed since the previous draw |
| CRIMSON_CONTROL_STATE_ACTIVATED | Control was activated |
| CRIMSON_CONTROL_STATE_POPUP_OPEN | An associated popup, editor, or capture is open |
| CRIMSON_CONTROL_STATE_EXIT_UP | Focused control did not consume Up navigation |
| CRIMSON_CONTROL_STATE_EXIT_DOWN | Focused control did not consume Down navigation |
| CRIMSON_CONTROL_STATE_EXIT_LEFT | Focused control did not consume Left navigation |
| CRIMSON_CONTROL_STATE_EXIT_RIGHT | Focused control did not consume Right navigation |

CrimsonThemePalette fields filled by get_theme_palette (set struct_size to sizeof(CrimsonThemePalette) before calling):

| Field | Meaning |
| --- | --- |
| white, gold, yellow | Primary text, focused accent, and title accent colors |
| text_dim, disabled | Secondary description text and disabled control color |
| panel_bg, row_hover | Native translucent panel background and hover wash tint |
| gauge_fill, gauge_back, gauge_border | Slider track fill, trough background, and border colors |
| status_ok, status_warning, status_error | Semantic green, warning gold, and error red colors |

Call focus_control to assign shared host focus to an embedded control or pass null for item_key to clear it. While an embedded control is focused or clicked, the host processes control interactions (slider dragging, arrow stepping, toggles, dropdowns, keybind capture, inline or multiline text editing, and file pickers) before passing unconsumed directional exit signals back to the page. Call get_theme_palette to read the active CrimsonThemePalette colors so custom visuals match the native menu.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void RenderWithControls(crimson::App& app, const CrimsonCustomRenderContext& ctx) {
    CrimsonThemePalette palette{};
    app.GetThemePalette(palette);

    const uint32_t state = app.DrawControl(
        "general", "Intensity",
        ctx.left + 20.0f, ctx.top + 20.0f, ctx.left + 620.0f, ctx.top + 73.0f);
    if (state & CRIMSON_CONTROL_STATE_EXIT_DOWN) {
        app.FocusControl("general", "ApplyAction");
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void RenderWithControlsLegacy(const crimson::Mod& mod, const CrimsonCustomRenderContext& ctx) {
    CrimsonThemePalette palette{};
    mod.GetThemePalette(palette);
    const uint32_t state = mod.DrawControl(
        "general", "Intensity",
        ctx.left + 20.0f, ctx.top + 20.0f, ctx.left + 620.0f, ctx.top + 73.0f);
    if (state & CRIMSON_CONTROL_STATE_EXIT_DOWN) {
        mod.FocusControl("general", "ApplyAction");
    }
}
```

#### C API

```c
void RenderWithControlsC(const CrimsonModMenuApiV1* api, const CrimsonCustomRenderContext* ctx) {
    if (!api || !CRIMSON_API_HAS(*api, draw_control)) return;
    CrimsonThemePalette palette = {0};
    palette.struct_size = sizeof(palette);
    if (CRIMSON_API_HAS(*api, get_theme_palette)) api->get_theme_palette(&palette);

    const uint32_t state = api->draw_control(
        "com.example.preview", "general", "Intensity",
        ctx->left + 20.0f, ctx->top + 20.0f, ctx->left + 620.0f, ctx->top + 73.0f, NULL);
    if ((state & CRIMSON_CONTROL_STATE_EXIT_DOWN) && CRIMSON_API_HAS(*api, focus_control)) {
        api->focus_control("com.example.preview", "general", "ApplyAction");
    }
}
```

<!-- sdk-tabs:end -->

## Embedded control examples by type

Every single-row control registered in a tab can be drawn inside a custom page, custom tab, or custom row using draw_control. Register the items normally in get_tab_content (the host loads the tab lazily if the player has not visited it), then call draw_control in on_render with a 1920 by 1080 rectangle.

### Toggle (CRIMSON_CONTROL_TOGGLE)

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t state = app.DrawControl("general", "FeatureEnabled", x, y, x + 600.0f, y + 53.0f);
if (state & CRIMSON_CONTROL_STATE_CHANGED) { /* value toggled */ }
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t state = mod.DrawControl("general", "FeatureEnabled", x, y, x + 600.0f, y + 53.0f);
```

#### C API

```c
const uint32_t state = api->draw_control("com.example.preview", "general", "FeatureEnabled", x, y, x + 600.0f, y + 53.0f, NULL);
```

<!-- sdk-tabs:end -->

### Slider (CRIMSON_CONTROL_SLIDER)

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t state = app.DrawControl("general", "Opacity", x, y, x + 600.0f, y + 53.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t state = mod.DrawControl("general", "Opacity", x, y, x + 600.0f, y + 53.0f);
```

#### C API

```c
const uint32_t state = api->draw_control("com.example.preview", "general", "Opacity", x, y, x + 600.0f, y + 53.0f, NULL);
```

<!-- sdk-tabs:end -->

### Number (CRIMSON_CONTROL_NUMBER)

Supports arrow stepping and activating to edit the number directly.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t state = app.DrawControl("general", "MaxCount", x, y, x + 600.0f, y + 53.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t state = mod.DrawControl("general", "MaxCount", x, y, x + 600.0f, y + 53.0f);
```

#### C API

```c
const uint32_t state = api->draw_control("com.example.preview", "general", "MaxCount", x, y, x + 600.0f, y + 53.0f, NULL);
```

<!-- sdk-tabs:end -->

### Dropdown (CRIMSON_CONTROL_DROPDOWN)

Supports arrow cycling and opens the searchable picker modal above the page when option_count exceeds 256.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t state = app.DrawControl("general", "PresetMode", x, y, x + 600.0f, y + 53.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t state = mod.DrawControl("general", "PresetMode", x, y, x + 600.0f, y + 53.0f);
```

#### C API

```c
const uint32_t state = api->draw_control("com.example.preview", "general", "PresetMode", x, y, x + 600.0f, y + 53.0f, NULL);
```

<!-- sdk-tabs:end -->

### Enum button (CRIMSON_CONTROL_ENUM_BUTTON)

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t state = app.DrawControl("general", "ProfileSelect", x, y, x + 600.0f, y + 53.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t state = mod.DrawControl("general", "ProfileSelect", x, y, x + 600.0f, y + 53.0f);
```

#### C API

```c
const uint32_t state = api->draw_control("com.example.preview", "general", "ProfileSelect", x, y, x + 600.0f, y + 53.0f, NULL);
```

<!-- sdk-tabs:end -->

### Button & empty row (CRIMSON_CONTROL_BUTTON, CRIMSON_CONTROL_EMPTY_ROW)

Supports optional confirm_message confirmation modals rendered above the page, and CRIMSON_CONTROL_DRAW_CONTROL_ONLY for standalone button plates.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
CrimsonControlDrawOptions opts{};
opts.struct_size = sizeof(opts);
opts.flags = CRIMSON_CONTROL_DRAW_NO_BACKGROUND | CRIMSON_CONTROL_DRAW_CONTROL_ONLY;
const uint32_t state = app.DrawControl("general", "ApplyAction", x, y, x + 240.0f, y + 53.0f, &opts);
if (state & CRIMSON_CONTROL_STATE_ACTIVATED) { /* button triggered */ }
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonControlDrawOptions opts{};
opts.struct_size = sizeof(opts);
opts.flags = CRIMSON_CONTROL_DRAW_NO_BACKGROUND | CRIMSON_CONTROL_DRAW_CONTROL_ONLY;
const uint32_t state = mod.DrawControl("general", "ApplyAction", x, y, x + 240.0f, y + 53.0f, &opts);
```

#### C API

```c
CrimsonControlDrawOptions opts = {0};
opts.struct_size = sizeof(opts);
opts.flags = CRIMSON_CONTROL_DRAW_NO_BACKGROUND | CRIMSON_CONTROL_DRAW_CONTROL_ONLY;
const uint32_t state = api->draw_control("com.example.preview", "general", "ApplyAction", x, y, x + 240.0f, y + 53.0f, &opts);
```

<!-- sdk-tabs:end -->

### Keybind & gamepad bind (CRIMSON_CONTROL_KEYBIND, CRIMSON_CONTROL_GAMEPAD_BIND)

Activating enters host keybind or gamepad capture; Delete clears the binding and Esc or B cancels capture.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t keyState = app.DrawControl("general", "ToggleKey", x, y, x + 600.0f, y + 53.0f);
const uint32_t padState = app.DrawControl("general", "TogglePad", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t keyState = mod.DrawControl("general", "ToggleKey", x, y, x + 600.0f, y + 53.0f);
const uint32_t padState = mod.DrawControl("general", "TogglePad", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### C API

```c
const uint32_t keyState = api->draw_control("com.example.preview", "general", "ToggleKey", x, y, x + 600.0f, y + 53.0f, NULL);
const uint32_t padState = api->draw_control("com.example.preview", "general", "TogglePad", x, y + 60.0f, x + 600.0f, y + 113.0f, NULL);
```

<!-- sdk-tabs:end -->

### Single-line & multiline text (CRIMSON_CONTROL_TEXT, CRIMSON_CONTROL_MULTILINE_TEXT)

Activating starts inline text editing (with IME & virtual keyboard support) or opens the multiline editor modal above the page.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t singleState = app.DrawControl("general", "ProfileName", x, y, x + 600.0f, y + 53.0f);
const uint32_t multiState = app.DrawControl("general", "Notes", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t singleState = mod.DrawControl("general", "ProfileName", x, y, x + 600.0f, y + 53.0f);
const uint32_t multiState = mod.DrawControl("general", "Notes", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### C API

```c
const uint32_t singleState = api->draw_control("com.example.preview", "general", "ProfileName", x, y, x + 600.0f, y + 53.0f, NULL);
const uint32_t multiState = api->draw_control("com.example.preview", "general", "Notes", x, y + 60.0f, x + 600.0f, y + 113.0f, NULL);
```

<!-- sdk-tabs:end -->

### Date & time (CRIMSON_CONTROL_DATE, CRIMSON_CONTROL_TIME)

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t dateState = app.DrawControl("general", "TargetDate", x, y, x + 600.0f, y + 53.0f);
const uint32_t timeState = app.DrawControl("general", "TargetTime", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t dateState = mod.DrawControl("general", "TargetDate", x, y, x + 600.0f, y + 53.0f);
const uint32_t timeState = mod.DrawControl("general", "TargetTime", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### C API

```c
const uint32_t dateState = api->draw_control("com.example.preview", "general", "TargetDate", x, y, x + 600.0f, y + 53.0f, NULL);
const uint32_t timeState = api->draw_control("com.example.preview", "general", "TargetTime", x, y + 60.0f, x + 600.0f, y + 113.0f, NULL);
```

<!-- sdk-tabs:end -->

### Reorder item (CRIMSON_CONTROL_REORDER_ITEM)

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t state = app.DrawControl("general", "LayerOrder0", x, y, x + 600.0f, y + 53.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t state = mod.DrawControl("general", "LayerOrder0", x, y, x + 600.0f, y + 53.0f);
```

#### C API

```c
const uint32_t state = api->draw_control("com.example.preview", "general", "LayerOrder0", x, y, x + 600.0f, y + 53.0f, NULL);
```

<!-- sdk-tabs:end -->

### File path & font picker (CRIMSON_CONTROL_FILE_PATH, CRIMSON_CONTROL_FONT)

Activating opens the full-screen native file browser, folder selector, save dialog, or font picker above the custom page.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t fileState = app.DrawControl("general", "ExportPath", x, y, x + 600.0f, y + 53.0f);
const uint32_t fontState = app.DrawControl("general", "DisplayFont", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t fileState = mod.DrawControl("general", "ExportPath", x, y, x + 600.0f, y + 53.0f);
const uint32_t fontState = mod.DrawControl("general", "DisplayFont", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### C API

```c
const uint32_t fileState = api->draw_control("com.example.preview", "general", "ExportPath", x, y, x + 600.0f, y + 53.0f, NULL);
const uint32_t fontState = api->draw_control("com.example.preview", "general", "DisplayFont", x, y + 60.0f, x + 600.0f, y + 113.0f, NULL);
```

<!-- sdk-tabs:end -->

### Range slider (CRIMSON_CONTROL_RANGE_SLIDER)

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
const uint32_t state = app.DrawControl("general", "ValueRange", x, y, x + 600.0f, y + 53.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
const uint32_t state = mod.DrawControl("general", "ValueRange", x, y, x + 600.0f, y + 53.0f);
```

#### C API

```c
const uint32_t state = api->draw_control("com.example.preview", "general", "ValueRange", x, y, x + 600.0f, y + 53.0f, NULL);
```

<!-- sdk-tabs:end -->

### Progress bar & status badge (CRIMSON_CONTROL_PROGRESS_BAR, CRIMSON_CONTROL_STATUS_BADGE)

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
app.DrawControl("status", "ScanProgress", x, y, x + 600.0f, y + 53.0f);
app.DrawControl("status", "WorkerState", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
mod.DrawControl("status", "ScanProgress", x, y, x + 600.0f, y + 53.0f);
mod.DrawControl("status", "WorkerState", x, y + 60.0f, x + 600.0f, y + 113.0f);
```

#### C API

```c
api->draw_control("com.example.preview", "status", "ScanProgress", x, y, x + 600.0f, y + 53.0f, NULL);
api->draw_control("com.example.preview", "status", "WorkerState", x, y + 60.0f, x + 600.0f, y + 113.0f, NULL);
```

<!-- sdk-tabs:end -->

### Color preview & long text (CRIMSON_CONTROL_COLOR, CRIMSON_CONTROL_COLOR_RGB, CRIMSON_CONTROL_LONG_TEXT)

Color items render their swatch and hex header inside the rectangle. Long text items render their description block or attached chart.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
app.DrawControl("general", "AccentColor", x, y, x + 600.0f, y + 53.0f);
app.DrawControl("status", "TelemetryChart", x, y + 60.0f, x + 600.0f, y + 240.0f);
```

#### Legacy 1.1.0 C++ SDK

```cpp
mod.DrawControl("general", "AccentColor", x, y, x + 600.0f, y + 53.0f);
mod.DrawControl("status", "TelemetryChart", x, y + 60.0f, x + 600.0f, y + 240.0f);
```

#### C API

```c
api->draw_control("com.example.preview", "general", "AccentColor", x, y, x + 600.0f, y + 53.0f, NULL);
api->draw_control("com.example.preview", "status", "TelemetryChart", x, y + 60.0f, x + 600.0f, y + 240.0f, NULL);
```

<!-- sdk-tabs:end -->
