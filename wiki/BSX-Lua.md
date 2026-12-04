# BSX Lua Integration

The recommended way to present BSX Lua settings in Crimson Mod Menu is a shared integration that consumes BSX's UI snapshots and settings services. Lua mods keep their normal bsx.ui.mcm, bsx.ui.panel, and settings.ini interfaces. Crimson Mod Menu or one shared bridge translates them into Crimson Mod Menu controls and sends actions back through BSX's queue. Safe tier scripts need no FFI, Native approval, or individual C++ adapter for this route.

BSX provides the service interfaces; automatic presentation in Crimson Mod Menu still requires a Crimson Mod Menu integration or an installed compatible bridge. This guide describes that integration contract, a Safe tier panel example, and an optional Native FFI menu monitor. Crimson Mod Menu currently provides no packaged BSX bridge or automatic Lua mod discovery.

## Compatibility and requirements

| Component | Requirement |
| --- | --- |
| Platform | Windows x64, with BSX and Crimson Mod Menu loaded in the same game process |
| Crimson Mod Menu product baseline | 1.1.0; see [Versions](Versions.md) for compatibility |
| Crimson Mod Menu API version | 1, negotiated with CrimsonModMenu_GetApi |
| Crimson Mod Menu registration ABI | 1, required when an adapter registers a settings mod |
| BSX baseline | BSX 0.4.0 documentation and the maintainer's service integration guidance; check export and service availability in the installed build |
| Shared integration | BSX.Lua.dll supplies the Lua UI and settings services; a Crimson Mod Menu integration or shared bridge consumes them |
| Safe panel example | Lua API 4, uses containing ui, with no Native or Changes request |
| Native compatibility | native set to true works with every lua_api value from 3 through 8 in BSX 0.4.0 |
| Native permission | Separate approval of the script folder's static file SHA-256 when the script requests Native access |
| FFI execution | Native scripts use the documented interpreted FFI mode |

Product versions, the BSX Lua API level, BSX service contracts, the Crimson Mod Menu API version, and the Crimson Mod Menu registration ABI are independent. The 5 in BSX.Lua.UI/5 identifies a BSX service contract, not a requirement to set lua_api to 5. Every Crimson Mod Menu operation uses the same CrimsonModMenuApiV1 table obtained through CrimsonModMenu_GetApi. The current Windows x64 table contains 56 operations in 456 bytes. The FFI monitor below requests a compatible 384 byte prefix containing the first 47 operations, which includes everything it uses. [Versions](Versions.md#compatible-table-prefixes) describes the later members.

The [BSX integration guide](https://cdal-dev.github.io/status/docs.html#bsx-integration) describes service discovery and the native and Lua boundaries. The [interoperability guide](https://cdal-dev.github.io/status/docs.html#interop) explains script dependencies, exports, shared hooks, and overlay state. The [BSX Lua guide](https://cdal-dev.github.io/status/docs.html#lua-guide) covers approval and configuration. The [Lua API reference](https://cdal-dev.github.io/status/lua-api.html) documents script calls. Native approval grants native code capabilities and should be reserved for scripts the player trusts.

The script folder's top level settings.ini is excluded from BSX's static file approval hash. Editing that file does not revoke Native or Changes approval. Editing static script files changes the approval hash and can require renewed approval. A settings.ini in a subfolder is hashed like other static files. Reloading configuration and approving executable content are separate operations.

Native scripts retain functions available at their selected Lua API level. config.set, config.save, bsx.off, and callback handles work with Native on API 4 through 8; bsx.every works with Native on API 7 and 8. The optional monitor uses API 3 simply because its calls need no newer API. Native permission does not automatically grant the separate Changes tier.

## Choose an integration approach

| Need | Approach |
| --- | --- |
| Present BSX Lua settings in Crimson Mod Menu | Prefer one shared integration consuming BSX.Lua.UI/5 and BSX.Lua.Settings/1 |
| Coordinate Lua input capture with Crimson Mod Menu | Integrate BSX.ExternalMenu.State/1 so BSX can yield capture while the external menu is open |
| Query Crimson Mod Menu directly from a Native script | Call the negotiated is_menu_open function from a BSX callback |
| Discover another BSX Lua script | Use bsx.mods.get and that script's bsx.export functions on supported Lua API levels |
| Resolve an ASI C API | Acquire the loaded module and resolve its exported entry point with Windows FFI |
| Expose custom native features beyond the shared services | Implement an adapter with explicit ownership and thread coordination |
| Draw a Crimson Mod Menu overlay, custom page, or text editor | Keep Crimson Mod Menu rendering and editor operations in native Crimson Mod Menu render callbacks |

bsx.mods.get discovers cooperating BSX Lua scripts. It does not resolve ASI exports. Likewise, bsx.bus is a script communication facility; an ASI does not automatically become a bus provider.

## Shared service integration

BSX.Lua.dll already owns the Lua state, configuration, and script callbacks. Its UI service exposes snapshots that native callers can read safely, and accepts actions that BSX delivers on FRAME. A bridge translates data between these services and Crimson Mod Menu without calling Lua functions from Crimson Mod Menu threads.

### Discover services

An ordinary BSX plugin queries services with bsx_interface.get_service. A standalone ASI can resolve the bsx_get_service export on the loaded BSX.asi and call it using bsx_get_service_fn with the exact service name. The maintainer has announced this export for standalone integrations; detect it at runtime because an installed BSX build may predate it. A missing export or service means the integration is unavailable or still loading.

| Service name | Public type or role | Operations and behavior |
| --- | --- | --- |
| BSX.Lua.UI/5 | bsx_lua_ui_service_v5, provided by BSX.Lua.dll | snapshot copies Lua panel and MCM widgets safely across threads; submit_action queues widget actions for BSX FRAME delivery |
| BSX.Lua.Settings/1 | bsx_lua_settings_service_v1, provided by BSX.Lua.dll | list_entries inspects a loaded script's settings.ini; set_entry updates or appends an entry atomically while preserving comments |
| BSX.ExternalMenu.State/1 | External menu state coordination contract announced by the BSX maintainer | Lets BSX release Lua input capture while the external menu is open; the integration must supply the external menu state according to that contract |

Use the exact public BSX service declarations for the installed SDK. Check struct_size, api_version, and every required function pointer before use. Retain the provider's valid lifetime; a reference to BSX.asi alone does not guarantee that a service supplied by BSX.Lua.dll remains available through plugin unload. Retry discovery after provider loading and stop calls before provider teardown. BSX plugins can recheck optional services at BSX_EVENT_PLUGINS_LOADED.

The new lookup export is service discovery, not a general mechanism for installing arbitrary C callbacks in sandboxed Lua. Treat the external menu contract as a separately detected capability and use its documented registration and lifetime rules. An older build may provide UI and settings services while lacking the new lookup export or external menu coordination.

### Map widgets and return actions

1. Discover the UI and settings services, then connect to Crimson Mod Menu through its single GetApi entry point. Check each capability needed for the controls being presented.
2. Read a UI snapshot into storage owned by the integration. Preserve script, panel, and widget identities; display labels alone are unsuitable identifiers. Keep the snapshot valid while Crimson Mod Menu consumes its strings and descriptors.
3. Register Crimson Mod Menu content callbacks that return the current owned snapshot. Map supported widget types to corresponding Crimson Mod Menu controls. Respect disabled states, value types, ranges, and option identities. Show a clear fallback for unsupported widgets. Buttons remain separate settings rows.
4. Translate a Crimson Mod Menu interaction into the BSX widget action expected by submit_action. Check its result and report refused actions. Queue acceptance is distinct from execution and disk persistence; confirm the next published snapshot before presenting a change as applied.
5. Let BSX invoke the script's callback on FRAME. Refresh the Crimson Mod Menu representation from later snapshots. A Crimson Mod Menu callback must not wait for the next BSX frame or directly enter the Lua VM.
6. On script stop or reload, retire its old control identities and discard stale pending interactions. Always rebuild cleanly from the new script instance with fresh widget identities.

For example, changing a checkbox in Crimson Mod Menu submits the corresponding Boolean widget action. BSX runs that checkbox's Lua callback on FRAME and publishes the resulting state. Clicking a Save button submits its button action, letting the script run config.save through its normal callback.

### Optional notifications

A bridge that offers notifications can register an owner in Crimson Mod Menu and submit copied message data through show_toast in the same CrimsonModMenuApiV1 table. Check that member before use and handle a zero result. The bridge defines when an action merits feedback and how scripts request it.

| CrimsonToastStyle | Value | Presentation |
| --- | --- | --- |
| CRIMSON_TOAST_SHORT | 0 | Centered short message |
| CRIMSON_TOAST_PANEL | 1 | Upper left ink panel with an optional title |
| CRIMSON_TOAST_EVENT | 2 | Upper left event notification with a left icon, 24 pixel gold title and 19 pixel white body at the reference display scale |

All three styles use CrimsonToast with configurable hold, entrance and exit times. CrimsonToastDefaults sets a 3 second hold and 0.5 seconds each for entrance and exit; changing style keeps those defaults. Retain strings through the submission call, then release them after Crimson Mod Menu has copied them. Stop producers before unregistering the notification owner. The [Toast guide](Toasts.md) covers text limits, queue behavior, updates and dismissal. The optional FFI monitor below only queries menu state; a notification integration needs complete descriptor declarations and its own registration lifecycle.

### Edit settings and preserve persistence ownership

The settings service supports scripts that use settings.ini even when they have no MCM panel. list_entries provides existing entries, not a complete application schema. Use declared widget types when available; a raw INI string does not establish a Boolean type, numeric range, default value, or gameplay meaning. The documented list_entries limit is 64 entries, so a partial listing must not replace an entire configuration.

For direct INI editing, validate the entry and send it to set_entry. Honor its result and reread the settings afterward. An atomic entry update does not imply an atomic transaction across several set_entry calls. Keep unrelated keys and comments intact. Follow BSX's reload behavior before claiming that the running mod has applied the new value: a script may read its configuration only at initialization.

For widget editing, let the script own configuration updates and saving. bsx.ui.mcm provides settings backed controls with Reset Defaults and Save INI actions. A panel script can call config.set to update its in memory configuration and config.save to persist it. Preserve that distinction when mapping actions into Crimson Mod Menu. Do not also write the same value through set_entry unless the integration explicitly defines that behavior.

BSX remains the persistence owner for these script settings. Crimson Mod Menu [host persistence](Host-Persistence.md) writes a different configuration store; enabling it for mirrored BSX values would not by itself update the script's settings.ini. If Crimson Mod Menu presents its own Save action, the bridge must implement and document how it invokes the appropriate BSX save behavior. A generic UI snapshot does not identify arbitrary script save semantics automatically.

### Input and rendering coexistence

Integrate BSX.ExternalMenu.State/1 so Crimson Mod Menu's open state is visible to BSX and Lua input capture yields while Crimson Mod Menu is open. Clear that state as part of menu closure and integration teardown. Querying is_menu_open from a separate Lua script does not publish the external menu service automatically.

This service addresses Lua capture coordination. DXGI presentation, WndProc chaining, cursor restoration, RawInput, and controller handling still need coexistence testing with Crimson Mod Menu and BSX Overlay together. Keep Crimson Mod Menu drawing in its render callbacks and BSX action delivery on FRAME. Verify both menu open orders, focus changes, keyboard and mouse input, gamepad input, script reload, and return of game controls after closing each menu.

## Script interoperability and load order

The shared menu integration presents script controls. Scripts can independently cooperate through exports, dependencies, and the event bus described in the [BSX interoperability guide](https://cdal-dev.github.io/status/docs.html#interop).

| Mechanism | Contract | Integration responsibility |
| --- | --- | --- |
| bsx.export | Lua API 4 and later publishes a named Lua function for other scripts | Exchange plain data and retain only script owned state; exports disappear when the producer stops or reloads |
| requires in script.json | Lists script folder identities that must start before the consumer | Missing dependencies or dependency cycles disable the consumer with a diagnostic; this is separate from Lua require and native service discovery |
| bsx.mods.get | Looks up a running script's exported function proxy | Handle an unavailable producer and recheck when script lifetimes change; the proxy is not a native function pointer |
| bsx.bus.on and bsx.bus.emit | Publish and subscribe without a hard dependency between scripts | Deliver bounded plain data on FRAME; keep the returned subscription handle and cancel it when the feature stops |
| bsx.bus.provide and bsx.bus.call | A named request provider is invoked synchronously on FRAME within script budgets | Handle unavailable providers and errors cleanly, keeping all work bounded to a single frame budget |

A bridge discovering running panels does not need to add a dependency to every script manifest. A script that requires a helper library should declare that dependency itself. Neither requires nor the bus turns an ASI into a callable Lua library; the native bridge uses the BSX C services.

### Gameplay conflicts and menu ordering

Shared Lua game.hooks entries compose in effective priority and script identity order. Each entry applies its multiplier and then its additive value; higher priorities run later, with the documented range from -1000 through 1000. The player's priority and mute overrides are persisted in BSX's lua_overrides.ini. A Crimson Mod Menu page displaying those controls should use BSX.Lua.Conflicts/1 operations snapshot_json, set_hook_override, and clear_overrides, with the same service ABI and lifetime checks.

Script dependency order, gameplay hook priority, and Crimson Mod Menu menu display order are separate concepts. Reordering a page must not silently change gameplay priority or script startup dependencies. Keep hook mutation tied to an explicit player action and preserve a way to clear an override.

BSX.Overlay.State/1 reports whether the BSX Overlay is open through is_open. It lets cooperating mods yield their own camera or input capture to that overlay. BSX.ExternalMenu.State/1 covers an external menu such as Crimson Mod Menu; always implement the specific service matching your overlay role.

For native gameplay hooks, the interoperability guide recommends CDAL shared FunctionHook, MidHook, and Patch ownership with the mod's name. Shared hook chains and overlap diagnostics help coordinate participants using CDAL. They do not establish that independently installed DXGI or WndProc hooks already coexist. Diagnose hook overlaps through CDAL's hooks.log and test the actual menu combination.

## Example: Safe tier settings panel

This example publishes an enable checkbox, a diagnostic action, and an explicit Save settings button through bsx.ui.panel. It is suitable input for a compatible shared integration. BSX Overlay can display it directly when its UI is enabled; its appearance in Crimson Mod Menu depends on the bridge being installed and active.

Create a folder under the configured BSX scripts directory with this script.json:

```json
{
  "name": "Shared Menu Example",
  "version": "1.0.0",
  "lua_api": 4,
  "uses": ["ui"]
}
```

Use this top level settings.ini:

```ini
[General]
Enabled=true
```

Use this main.lua:

```lua
local state = {
    enabled = config.bool("General", "Enabled", true),
    dirty = false,
    stopping = false
}
local panel
local enabled_widget

local function save_settings()
    if state.stopping then return end
    local called, saved, reason = pcall(config.save)
    if called and saved then
        state.dirty = false
        bsx.log("Shared Menu Example: settings saved")
    else
        bsx.log("Shared Menu Example: save failed: " ..
            tostring(called and reason or saved))
    end
end

local ok, reason = pcall(function()
    panel = bsx.ui.panel("Shared Menu Example")
    enabled_widget = panel:checkbox("Enable example", state.enabled, function(value)
        if state.stopping then return end
        if type(value) ~= "boolean" then
            bsx.log("Shared Menu Example: invalid checkbox value")
            return
        end
        local updated, problem = pcall(config.set, "General", "Enabled", value)
        if not updated then
            pcall(function() panel:set_value(enabled_widget, state.enabled) end)
            bsx.log("Shared Menu Example: update failed: " .. tostring(problem))
            return
        end
        state.enabled = value
        state.dirty = true
    end)
    panel:button("Run example action", function()
        if state.stopping then return end
        bsx.log(state.enabled and "Shared Menu Example: action ran" or
            "Shared Menu Example: action disabled")
    end)
    panel:button("Save settings", save_settings)
end)

if not ok then
    state.stopping = true
    if panel then pcall(function() panel:remove() end) end
    bsx.log("Shared Menu Example: initialization failed: " .. tostring(reason))
    return
end

function on_unload()
    state.stopping = true
    if state.dirty then
        bsx.log("Shared Menu Example: unsaved changes discarded")
    end
    if panel then
        pcall(function() panel:remove() end)
        panel = nil
    end
end
```

The script owns its working state and the meaning of its action. BSX loads the configuration snapshot and invokes widget callbacks on FRAME. config.set changes the buffered value; config.save writes it while preserving comments and unrelated keys and suppressing reload caused by that save. A failed save keeps the dirty state for retry. This example deliberately discards unsaved changes on unload. BSX owns the script's retained widgets, and the script removes its panel during normal unload.

Change Enabled to false, run the action, and expect action disabled. Save, restart the script, and confirm the checkbox still reads false. A save failure should report save failed and remain retryable. Top level settings.ini edits never require renewed Native approval, and this script requests no Native access in the first place. Changing gameplay would require the permissions and API calls appropriate to that gameplay feature.

The same service route supports bsx.ui.mcm for authors who prefer a schema driven settings menu. Define the MCM schema, defaults, and any gameplay callbacks; BSX supplies its normal reset and save controls, and the shared integration translates the resulting widgets.

## Optional direct Native calls: Crimson Mod Menu contract

Resolve CrimsonModMenu_GetApi as a function returning int with the following arguments.

| Parameter | C type | Value for this example |
| --- | --- | --- |
| api_version | uint32_t | 1 |
| out_api | void* | Writable storage for a supported v1 table prefix |
| out_size | uint32_t | Size of that storage in bytes, obtained with ffi.sizeof |

A return value of 1 supplies the table. Verify its api_version and struct_size before calling a member. A return value of 0 leaves the destination unchanged and indicates an unsupported version, a null output pointer, insufficient storage or an incomplete member boundary. The example creates a fresh zeroed destination for each request.

The table's is_menu_open member takes no arguments and returns int: 1 means open and 0 means closed. In the example, sample_menu converts these to Lua true and false. An unavailable host or failed negotiation produces nil and a diagnostic instead, so a failed connection is distinct from a closed menu.

## Optional Native example: monitor menu state

The monitor reads Crimson Mod Menu state at a configurable interval and logs changes. It waits for a delayed host load, validates the ABI, and releases its module reference after every sample. It creates no Crimson Mod Menu registration, callback, editor, dialog, or overlay.

### 1. Create the script folder

Create a mod folder under the BSX Lua script location configured for your installation. Place script.json, settings.ini, and main.lua in that folder. Use the installed BSX runtime's loading procedure; Native approval remains a separate step.

Use this script.json:

```json
{
  "name": "Crimson Mod Menu Menu Monitor",
  "version": "1.0.0",
  "lua_api": 3,
  "native": true
}
```

This example calls Crimson Mod Menu through its exported interface and needs no game address IDs. The version string identifies the example mod. API 3 is sufficient for these calls; native set to true also works with API 4 through 8 in BSX 0.4.0.

Use this settings.ini:

```ini
[Crimson Mod Menu]
Enabled=true
PollMs=250
```

| Setting | Type | Default | Behavior |
| --- | --- | --- | --- |
| Enabled | Boolean | true | Starts monitoring when enabled |
| PollMs | Integer | 250 | Delay between samples, clamped to 100 through 5000 milliseconds |

BSX supplies the configuration snapshot. The monitor reads these values at initialization; let BSX reload the changed settings or reload the script to apply them. Editing the top level settings.ini leaves the Native approval hash unchanged. Editing static script files requires following the runtime's renewed approval procedure.

### 2. Declare the API

Start main.lua with the following block. Append the connection and polling block in the next step to the same file.

The CmmBsxApiV1 name is local to this example. Its member order and signatures match the public CrimsonModMenuApiV1 contract. Opaque declarations describe pointer parameters for operations this monitor does not call. Allocating those objects or using their callbacks requires their complete public type definitions and the lifecycle described later in this guide.

```lua
local available, ffi = pcall(require, "ffi")
if not available then
    bsx.log("Crimson Mod Menu monitor: FFI unavailable; check Native approval")
    return
end

if ffi.os ~= "Windows" or ffi.arch ~= "x64" then
    bsx.log("Crimson Mod Menu monitor: Windows x64 is required")
    return
end

ffi.cdef[[
typedef struct CrimsonModRegistration CrimsonModRegistration;
typedef struct CrimsonBindingFilter CrimsonBindingFilter;
typedef struct CrimsonModSettingItem CrimsonModSettingItem;
typedef struct CrimsonTextEditorStyle CrimsonTextEditorStyle;
typedef struct CrimsonModTabContent CrimsonModTabContent;
typedef struct CrimsonModCustomPageCallbacks CrimsonModCustomPageCallbacks;
typedef struct CrimsonVisibleItemInfo CrimsonVisibleItemInfo;
typedef struct CrimsonDrawTextParams CrimsonDrawTextParams;
typedef struct CrimsonItemCallbacks CrimsonItemCallbacks;
typedef struct CrimsonOverlayLayer CrimsonOverlayLayer;
typedef struct CrimsonDialogOptions CrimsonDialogOptions;
typedef uint64_t CrimsonTextEditorHandle;
typedef uint64_t CrimsonDialogHandle;
typedef uint64_t CrimsonToastHandle;
typedef struct CrimsonTabAction CrimsonTabAction;
typedef struct CrimsonItemIcon CrimsonItemIcon;
typedef struct CrimsonTableCellStyle CrimsonTableCellStyle;
typedef struct CrimsonSettingValue CrimsonSettingValue;
typedef struct CrimsonChart CrimsonChart;
typedef struct CrimsonToast CrimsonToast;
typedef struct CrimsonHotkeyListener CrimsonHotkeyListener;
typedef enum CrimsonRefreshScope {
    CRIMSON_REFRESH_MOD_LIST = 0,
    CRIMSON_REFRESH_MOD = 1,
    CRIMSON_REFRESH_TABS = 2,
    CRIMSON_REFRESH_TAB = 3
} CrimsonRefreshScope;

typedef struct CmmBsxApiV1 {
    uint32_t api_version;
    uint32_t struct_size;
    int (*register_mod)(const CrimsonModRegistration*);
    int (*unregister_mod)(const char*);
    int (*set_binding_filter)(const char*, const char*, const char*, const CrimsonBindingFilter*);
    int (*update_item)(const char*, const char*, const char*, const CrimsonModSettingItem*);
    CrimsonTextEditorHandle (*create_text_editor)(const char*, uint32_t, int);
    void (*destroy_text_editor)(CrimsonTextEditorHandle);
    void (*default_text_editor_style)(CrimsonTextEditorStyle*);
    uint32_t (*draw_text_editor)(CrimsonTextEditorHandle, void*, float, float, float, float, const CrimsonTextEditorStyle*);
    uint32_t (*get_text_editor_text)(CrimsonTextEditorHandle, char*, uint32_t);
    int (*set_text_editor_text)(CrimsonTextEditorHandle, const char*);
    int (*focus_text_editor)(CrimsonTextEditorHandle);
    int (*update_tab_content)(const char*, const char*, const CrimsonModTabContent*);
    int (*set_section_visible)(const char*, const char*, const char*, int);
    int (*open_custom_page)(const char*, const char*, const CrimsonModCustomPageCallbacks*, void*);
    int (*close_custom_page)(const char*);
    int (*get_visible_items)(const char*, CrimsonVisibleItemInfo*, uint32_t, uint32_t*);
    int (*is_menu_open)(void);
    int (*draw_text_utf8)(void*, const char*, float, float, float, float, const CrimsonDrawTextParams*);
    int (*draw_text_wide)(void*, const wchar_t*, float, float, float, float, const CrimsonDrawTextParams*);
    int (*refresh)(const char*, const char*, CrimsonRefreshScope);
    int (*set_item_callbacks)(const char*, const char*, const CrimsonItemCallbacks*);
    int (*set_overlay_layer)(const char*, const char*, const CrimsonOverlayLayer*);
    CrimsonDialogHandle (*show_dialog)(const char*, const CrimsonDialogOptions*);
    int (*close_dialog)(const char*, CrimsonDialogHandle);
    int (*set_tab_actions)(const char*, const char*, const CrimsonTabAction*, uint32_t);
    int (*set_tab_managed)(const char*, const char*, int);
    int (*set_item_presentation)(const char*, const char*, const char*, uint32_t);
    int (*set_item_icon)(const char*, const char*, const char*, const CrimsonItemIcon*);
    int (*set_table_cell_styles)(const char*, const char*, const char*, const CrimsonTableCellStyle*, uint32_t);
    int (*copy_active_language)(char*, uint32_t);
    int (*overlay_state)(const char*, const char*);
    int (*copy_game_font)(wchar_t*, uint32_t, void**);
    uint64_t (*game_font_revision)(void);
    int (*enable_host_persistence)(const char*, uint32_t);
    int (*get_stored_value)(const char*, const char*, const char*, CrimsonSettingValue*, char*, uint32_t, uint32_t*);
    int (*set_item_chart)(const char*, const char*, const char*, const CrimsonChart*);
    int (*push_chart_sample)(const char*, const char*, const char*, uint32_t, float);
    CrimsonToastHandle (*show_toast)(const char*, const CrimsonToast*);
    int (*cancel_toast)(const char*, CrimsonToastHandle);
    int (*set_hotkey_listener)(const char*, const char*, const CrimsonHotkeyListener*);
    int (*set_hotkey_enabled)(const char*, const char*, int);
    int (*audio_is_available)(void);
    int (*play_ui_sound)(uint32_t, float);
    int (*play_ui_event)(const char*, float);
    const char* (*ui_sound_event_name)(uint32_t);
    int (*update_toast)(const char*, CrimsonToastHandle, const CrimsonToast*);
    int (*dismiss_toast)(const char*, CrimsonToastHandle);
} CmmBsxApiV1;

typedef int (*CmmBsxGetApiFn)(uint32_t, void*, uint32_t);
int __stdcall GetModuleHandleExA(uint32_t, const char*, void**);
void* __stdcall GetProcAddress(void*, const char*);
int __stdcall FreeLibrary(void*);
]]

assert(ffi.sizeof("void*") == 8, "Crimson Mod Menu requires 64-bit pointers")
assert(ffi.sizeof("wchar_t") == 2, "Crimson Mod Menu requires Windows wide characters")
assert(ffi.sizeof("CmmBsxApiV1") == 384, "Unexpected Crimson Mod Menu v1 layout")
local kernel = ffi.load("kernel32.dll")
```

Allocate the declared 384 byte prefix and pass its size. A host may return a shorter supported member prefix, starting at 200 bytes. A declaration ending at is_menu_open is below that minimum. Keep every preceding member in its documented position; guessed padding or omitted fields can select a different function even when the allocation appears large enough. To use a later capability, extend the declaration in the documented order and check that the returned size covers its nonnull pointer.

### 3. Connect and poll

Append this block to main.lua:

```lua
local enabled = config.bool("Crimson Mod Menu", "Enabled", true)
local poll_ms = math.max(100, math.min(5000,
    config.int("Crimson Mod Menu", "PollMs", 250)))
local last_status = nil

local function sample_menu()
    local module = ffi.new("void*[1]")
    if kernel.GetModuleHandleExA(0, "CrimsonModMenu.asi", module) == 0 then
        return nil, "waiting for CrimsonModMenu.asi"
    end

    local ok, value, reason = pcall(function()
        local address = kernel.GetProcAddress(module[0], "CrimsonModMenu_GetApi")
        if address == nil then
            return nil, "CrimsonModMenu_GetApi is unavailable"
        end

        local query = ffi.cast("CmmBsxGetApiFn", address)
        local api = ffi.new("CmmBsxApiV1[1]")
        local size = ffi.sizeof("CmmBsxApiV1")
        if query(1, api, size) ~= 1 then
            return nil, "Crimson Mod Menu rejected API version 1"
        end
        local copied = tonumber(api[0].struct_size)
        if api[0].api_version ~= 1 or copied < 200 or copied > size or (copied - 200) % 8 ~= 0 then
            return nil, "Crimson Mod Menu returned an incompatible API table"
        end
        if api[0].is_menu_open == nil then
            return nil, "Crimson Mod Menu menu query is unavailable"
        end

        local state = api[0].is_menu_open()
        if state ~= 0 and state ~= 1 then
            return nil, "Crimson Mod Menu returned an unexpected menu state"
        end
        return state == 1
    end)

    if kernel.FreeLibrary(module[0]) == 0 then
        error("Crimson Mod Menu monitor: module reference release failed")
    end
    if not ok then
        return nil, "Lua call failed: " .. tostring(value)
    end
    return value, reason
end

local function poll()
    local menu_open, reason = sample_menu()
    local status
    if menu_open == nil then
        status = reason
    elseif menu_open then
        status = "menu open"
    else
        status = "menu closed"
    end

    if status ~= last_status then
        bsx.log("Crimson Mod Menu monitor: " .. status)
        last_status = status
    end
    bsx.after(poll_ms, poll)
end

if enabled then
    bsx.after(0, poll)
else
    bsx.log("Crimson Mod Menu monitor: disabled in settings.ini")
end
```

bsx.after schedules work on a later BSX FRAME. The callback reads a scalar query that can be called outside Crimson Mod Menu render callbacks. It never treats a BSX FRAME callback as permission to draw through Crimson Mod Menu.

GetModuleHandleExA with flags set to zero acquires a reference to an already loaded module. FreeLibrary releases that specific reference after the call, including a Lua error or rejected negotiation. No table or function pointer survives the sample. This prevents a module unload from invalidating a function pointer during the call; it does not replace coordinated Crimson Mod Menu shutdown. Stop scripts using Crimson Mod Menu before explicitly shutting down the host.

Do not pair FreeLibrary with an ordinary borrowed GetModuleHandle result. Do not call LoadLibrary on Crimson Mod Menu as a substitute for the game's mod loader. Native pcall contains Lua errors; it cannot make a wrong FFI signature, invalid pointer, or native memory fault safe.

### 4. Verify behavior

Enable the script through BSX and approve its Native hash. Start with Crimson Mod Menu available, then open and close the menu using the configured menu shortcut.

| Input or condition | Expected log suffix |
| --- | --- |
| Crimson Mod Menu has not loaded | waiting for CrimsonModMenu.asi |
| Crimson Mod Menu loads with the menu closed | menu closed |
| Player opens the menu | menu open |
| Player closes the menu | menu closed |
| Enabled is false at script initialization | disabled in settings.ini |
| API request returns 0 | Crimson Mod Menu rejected API version 1 |

Repeated identical states produce no additional log message. The first successful sample reports the current state. A later sample retries a missing host or an unavailable interface. The nominal interval is PollMs, with delivery subject to BSX FRAME scheduling.

### 5. Configuration and cleanup responsibilities

The monitor has no settings editor and changes no persisted configuration. The mod author owns settings.ini and its defaults; the player edits that file when configuration changes are needed. last_status is temporary observation state and is intentionally discarded on reload. Adding editable settings requires the persistence workflow below.

All callbacks in this example belong to BSX scheduling. No Lua function pointer is passed to Crimson Mod Menu. Stop or reload the script through BSX so its queued work is discarded. Each completed sample has already released its native module reference, and the runtime owns the remaining Lua values. There is no Crimson Mod Menu registration to unregister and no reason to call CrimsonModMenu_Shutdown.

## Custom adapters beyond the shared services

Use the shared UI and settings services for standard BSX script controls. A custom native adapter is appropriate when a mod needs behavior those services do not express. Its author must define the communication interface and lifetime; sandboxed Lua does not accept arbitrary native callbacks merely because an ASI exports them. Direct FFI access to such an adapter requires Native approval. The following responsibilities apply to that custom route and to native state owned by a shared bridge.

1. Initialize the native adapter outside module loader callbacks. Connect to Crimson Mod Menu, validate the complete API table, load and validate the mod's saved configuration, and publish a complete owned settings snapshot.
2. Register a stable mod_id with registration ABI 1 and the exact CrimsonModRegistration size. Supply native get_tabs, get_tab_content, on_setting_changed, reset_defaults, and on_save_config callbacks as appropriate. Check register_mod's result.
3. Have query callbacks return persistent native arrays and strings. The menu can request those values synchronously, including during a refresh or language change. Serve the current snapshot without waiting for Lua.
4. In on_setting_changed, validate the tab key, item key, value type, and range. Update synchronized native working state, deep copy the event, and enqueue it for the script. Lua consumes the queue only from its own BSX execution callbacks and applies the gameplay effect there.
5. When Lua changes settings itself, update the adapter's authoritative snapshot and use update_item, update_tab_content, or refresh where appropriate. Return the same current values from later queries. Keep persisted state and pending changes explicitly distinguishable.
6. Handle reset_defaults in the same state model. A null tab key means all tabs. Queue the resulting gameplay updates and keep any unsaved state visible to the mod's persistence logic.
7. Handle saving and stopping using the procedures below. Retain every callback target and its state for as long as Crimson Mod Menu can still invoke it.

For an enable toggle, the event has tab key General, item key Enabled, value type CRIMSON_VALUE_BOOL, and bool_val equal to 1 or 0. The adapter converts this to owned data such as a Boolean enabled field. Lua receives that copied value and applies it to the mod; no CrimsonSettingValue pointer crosses into deferred script work.

| Responsibility | Native adapter | BSX Lua script |
| --- | --- | --- |
| API connection | Negotiate Crimson Mod Menu, validate types, coordinate host lifetime | Check whether the adapter is available |
| Identity and content | Own registration, arrays, strings, and current snapshots | Supply intended settings and localized content through the adapter's documented interface |
| Player changes | Validate and copy Crimson Mod Menu events into a synchronized queue | Drain events on BSX callbacks and apply gameplay behavior |
| Configuration load | Load complete validated state, or accept a validated script snapshot before registration | Supply defaults and game behavior consistent with loaded state |
| Configuration save | Capture complete owned snapshots and report write outcomes | Reflect success or failure and keep retryable unsaved state |
| Rendering | Draw and manage editors within Crimson Mod Menu render callbacks | Send owned drawing state and borrow the render target only within the active callback |
| Reload and stop | Detach the script session and retain native state through outstanding calls | Stop producing requests and abandon the old session |

See [Registration](Registration.md), [Settings](Settings.md), and [Examples](Examples.md) for the relevant Crimson Mod Menu callbacks and complete native API usage examples.

## Persistence for custom integrations

Crimson Mod Menu calls on_save_config with borrowed CrimsonModConfigEntry records for eligible settings in loaded tabs. Copy the tab keys, item keys, and string values before the callback returns. Merge those records into the complete owned mod configuration so settings from other tabs remain intact.

Choose one persistence owner. A native adapter can queue the complete snapshot to its writer, write a temporary file in the destination directory, check the result, and replace the destination only after a successful write. It reports an owned success or error result back to the script. The callback returns void, so returning from on_save_config does not report a successful disk write to Crimson Mod Menu. Keep the failed snapshot available for retry and tell the player when saving fails.

A script persistence owner needs an equivalent complete snapshot and a persistence facility for its selected Lua API level. config.set and config.save work with Safe scripts on API 4 and later and Native scripts on API 4 through 8 in BSX 0.4.0. The optional monitor selects API 3 and therefore does not use them. For an external settings editor, prefer the atomic set_entry operation of BSX.Lua.Settings/1. bsx.fs.write alone does not promise atomic replacement of a configuration; use a validated writer when implementing a separate file format.

Loading must validate types, ranges, and schema before publishing settings. A malformed file should produce an explicit diagnostic and a controlled fallback or recovery choice. Keep the complete last valid configuration available when a save fails. [Safety](Safety.md) covers file persistence and borrowed data in more detail.

## Callback, thread, and ownership rules

| Unsafe pattern | Trigger and consequence | Safer integration |
| --- | --- | --- |
| Pass an ffi.cast Lua callback directly into Crimson Mod Menu | Crimson Mod Menu calls it on a host thread or after the Lua state is replaced, risking concurrent VM entry or a stale callback jump | Register native callbacks and deliver copied events to the script's BSX execution context |
| Invoke a script handler directly from a mirrored Crimson Mod Menu control | The menu thread enters a Lua VM owned by BSX, risking concurrent access | Use BSX.Lua.UI/5 submit_action and let BSX dispatch on FRAME |
| Keep a service pointer after its provider stops | A valid BSX.asi handle alone does not preserve another plugin's service implementation | Coordinate the provider lifetime, stop calls before teardown, and discover services again after reload |
| Rewrite settings.ini using only visible entries | A bounded listing or loaded tab omits other keys, causing configuration loss | Use set_entry or the script's config.save ownership path and preserve unedited keys |
| Return pointers to temporary Lua cdata or strings | Garbage collection or script reload invalidates data Crimson Mod Menu is still consuming | Let the native adapter own response storage through consumption and outstanding calls |
| Wait for Lua inside a Crimson Mod Menu content or render callback | The script may need the same frame to progress, producing a stall or deadlock | Return an existing native snapshot and update it asynchronously |
| Draw from a BSX FRAME callback using a retained Crimson Mod Menu target | The thread or render context can differ, causing invalid graphics access | Draw during the Crimson Mod Menu callback that supplies the render context |
| Free callback state immediately after unregister_mod | A call already dispatched can still use that state | Use a completion barrier that covers dispatched and active calls, or retain native state through host lifetime |
| Reuse an old event queue after script reload | Events from an old registration can affect a new script instance | Associate requests and events with an adapter session generation and discard stale generations |
| Treat a module reference as ownership of Lua callbacks | A Windows module reference preserves native module code, not Lua closures or their VM | Manage native module lifetime, native state lifetime, and script session lifetime separately |
| Use Crimson Mod Menu shutdown to stop one Lua mod | The shared host stops for all participating mods | Unregister only the adapter's own mod and release its owned resources |

A strong Lua reference to a callback can prevent its collection while the VM exists. It does not establish thread affinity or keep the VM alive through reload. Direct callback registration therefore needs guarantees beyond merely storing the callback in a Lua table.

The adapter owns its native callback code and state, returned content storage, event queues, and any Crimson Mod Menu handles it creates. Crimson Mod Menu event arguments and render contexts remain borrowed. Copy strings before queuing; release owned native resources on their required threads. [Text](Text.md), [Dialogs](Dialogs.md), and [Overlays](Overlays.md) describe the feature specific lifetimes.

## Stopping an adapter integration

1. Mark the script session as stopping and reject new requests for it. Detach Lua delivery while retaining native callback state.
2. Close dialogs and custom pages while their native callbacks remain valid. Destroy editors and release render resources on the Crimson Mod Menu render callback thread.
3. Unregister the mod while Crimson Mod Menu is available. Stop producers and account for pending persistence work according to the mod's explicit save policy.
4. Complete a lifecycle barrier covering callbacks already dispatched, active callbacks, and adapter workers before releasing their state or unloading native code.
5. Release owned resources and host references. Start a new script session with a fresh generation and newly negotiated host interface when appropriate.

unregister_mod is registration removal, not a public callback drain operation. A counter that records only callbacks already entered can miss a callback that has been dispatched but has not entered yet. Where the loader and adapter cannot establish complete quiescence, keep the adapter module and retired callback state alive through the remaining host lifetime. Avoid using a fixed delay as a substitute for completion.

## Troubleshooting and validation

| Symptom | Check |
| --- | --- |
| require("ffi") fails | Native permission, the installed BSX runtime, the script hash, and the manifest API level |
| Monitor keeps waiting | Crimson Mod Menu installation and loading, the CrimsonModMenu.asi filename, and whether both components share the game process |
| Entry point is missing | Crimson Mod Menu version and the exact CrimsonModMenu_GetApi export name |
| API negotiation fails | Request version 1, writable storage, the complete declared table and Windows x64 alignment |
| Safe script panel appears in BSX but not Crimson Mod Menu | A compatible shared bridge must be installed and active; the monitor alone only queries state |
| bsx_get_service is missing | The installed BSX.asi may predate the announced standalone export; a BSX plugin can use its interface get_service instead |
| UI or settings service is unavailable | Provider loading, the exact service name, service ABI compatibility, and whether BSX.Lua.dll is active |
| Changing settings.ini appears to revoke approval | Confirm it is the script's top level settings.ini and check whether static script files also changed |
| config.save or bsx.every is unavailable in a Native script | Select Lua API 4 through 8 for config.save, or 7 through 8 for bsx.every; Native alone does not raise the selected API level |
| Lua input capture continues while Crimson Mod Menu is open | BSX.ExternalMenu.State/1 availability, its integration, current open state, and closure cleanup |
| Settings change but disappear after restart | Complete configuration ownership, save results, and loading the same saved values before registration |
| A reload crashes after opening the menu | Direct Lua callbacks, stale pointers, old session events, or missing callback lifetime coordination |
| Menu input or rendering stalls | Blocking callbacks, disk work on the host callback thread, or waiting for Lua |

For a shared bridge or custom adapter, validate a setting change, reset, save, restart, language change, missing provider, rejected ABI, write failure, and reload during active use. Exercise a save after visiting only one tab and confirm that untouched tab values survive. Test rejected or stale widget actions, cleanup with queued events pending, and BSX Overlay coexistence. Keep queued action acceptance, applied state, and successful persistence distinguishable.

The Safe panel can be exercised with the BSX offline runner and mock UI support. Its configuration logic and the Native monitor's ABI can also be checked with controlled test doubles. Those checks establish declaration and control flow compatibility. The BSX offline runner does not grant Native approval. Validate actual service discovery, permissions, FRAME scheduling, game loading, and teardown in the installed game before declaring a bridge combination supported.
