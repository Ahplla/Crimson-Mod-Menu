# BSX Lua SDK

The Crimson Mod Menu Lua SDK wraps ordinary bsx.ui.mcm configuration, value validation, failure reporting and owned resource cleanup. It works in BSX independently of Crimson Mod Menu. The [BSX Lua integration](BSX-Lua.md) presents its standard panels automatically when the preview menu is installed.

## Downloading & installing the module from GitHub

Download [crimson_menu.lua](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/sdk/bsx_lua/crimson_menu.lua) directly from the [sdk bsx_lua folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/sdk/bsx_lua) (inside the [Crimson Mod Menu GitHub repository](https://github.com/dofo7777/Crimson-Mod-Menu)). Place crimson_menu.lua inside your BSX script's lib folder and load it with require("lib.crimson_menu"). A complete working damage multiplier mod is available in the [damage_multiplier folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/examples/bsx_lua/damage_multiplier). BSX supports modules within the script folder; no FFI is needed. Include the module when approving a Changes script, because its static files contribute to the approval digest. Select Lua API 4 or newer and declare the capabilities used by the mod.

## Menu options

Call sdk.new with an options table. Schema controls use ordinary BSX MCM field names.

| Option | Meaning |
| --- | --- |
| title | Required nonempty title, fewer than 64 UTF-8 bytes |
| section | Default INI section, Main when omitted |
| schema | Ordered list of up to 100 schema entries |
| apply | Optional function receiving a copy of validated values; returns true or nil with a reason |
| apply_initial | Apply loaded settings during initialization, default true |
| on_error | Optional function receiving a failure message |

Stateful controls support checkbox, slider, combo, listbox, input_text, hotkey and color. Keys must be unique nonempty strings shorter than 64 bytes. Every control requires a valid default. Sliders require finite min and max values. Combo and listbox indices are one based and require nonempty items. Colors use #RRGGBBAA. Input text is shorter than 128 bytes and hotkey text is shorter than 64 bytes. Sections, separators, text and buttons may be included. Use the menu's apply callback for state changes; button actions use on_click.

Invalid loaded values fall back to the declared defaults. Invalid programmatic changes are rejected before gameplay application. MCM changes update the configuration cache; Save persists it. An apply failure retains the requested values for retry and sets last_error, so it must not be interpreted as a successful game change.

## Menu methods

| Method | Result and responsibility |
| --- | --- |
| get(key) | Current validated value; nil for an unknown key |
| set(key, value) | true on application success; nil and a reason on validation or application failure |
| apply() | Apply the current values again, useful after world readiness or approval |
| reset() | Restore defaults through the MCM controller and apply the resulting changes |
| save() | Persist through bsx.config.save and report success or failure |
| own(cleanup) | Register a cleanup function; functions run in reverse registration order |
| close() | Stop changes, run cleanup and remove the panel; repeated calls are harmless |

The standard MCM Save and Reset buttons remain available. Saving is explicit. Register callbacks and gameplay resources with own, and call close from on_unload. BSX may skip ordinary unload callbacks after a script error; rely on BSX's documented automatic cleanup for its own hook handles and event subscriptions too.

## Damage example

sdk.damage accepts dealt or taken and returns an effect with apply(enabled, multiplier) and close. Damage dealt accepts 0 through 20; damage taken accepts 0 through 5. The helper creates one game.hooks participant, updates that participant when settings change, pauses it on disable and removes it on close. It requires Changes approval, ServerCommands=1 and a ready world. Failure returns nil and the provider's reason.

The following purpose-written example loads configuration through MCM, keeps game state in one owned participant, retries on world readiness, reports errors and cleans up on unload. The author supplies a manifest with lua_api 4, changes true and the ui, player and server_commands capabilities.

```lua
local sdk = require("lib.crimson_menu")
local damage = sdk.damage("dealt")
local menu = sdk.new({
    title = "My Damage Settings", section = "Damage", apply_initial = false,
    schema = {
        { type = "checkbox", key = "Enabled", default = true },
        { type = "slider", key = "Multiplier", default = 2, min = 0, max = 20 },
    },
    apply = function(values)
        return damage:apply(values.Enabled, values.Multiplier)
    end,
    on_error = function(reason) bsx.log("Damage settings: " .. reason) end,
})
menu:own(function() damage:close() end)
local ready = bsx.on("world_ready", function() menu:apply() end)
menu:own(function() ready:stop() end)
menu:apply()
function on_unload() menu:close() end
```

The supplied damage example also provides a Retry button and failure toast. Its initial settings enable a multiplier of 2. In the official simulated-world runner it creates a panel and successfully applies the gameplay participant after WORLD_READY. This verifies host API behavior, not a real game's damage calculation.

## Validation and limits

Official runner tests cover malformed numeric settings, invalid types, NaN, duplicate keys, oversized text, hook reuse, disable, reset, save, exceptions and cleanup. Real-game testing must still establish damage scaling on the current game build, changes approval, restart persistence and simultaneous BSX Overlay use.

Ordinary BSX panels already integrate without adopting this SDK. The SDK is recommended for new Crimson Mod Menu examples so configuration and lifetime handling remain consistent. The module uses the project's MIT license; CDAL and BSX keep their separate source-available terms.
