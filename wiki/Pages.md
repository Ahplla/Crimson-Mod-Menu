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
