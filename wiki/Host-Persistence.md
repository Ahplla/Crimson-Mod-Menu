# Host persistence

Host persistence lets the menu store a mod's settings automatically inside Bin64\CrimsonModMenu\<mod_id>\<mod_id>.ini. Without it, a mod implements on_save_config and manages files itself as described in [Settings](Settings.md#saving). When both are active, the host saves its INI first and then invokes on_save_config. Tabs marked as managed by the mod (SetTabManaged) are excluded automatically.

## Storage format & atomic saves

Every tab becomes one section header and every writable setting becomes one key=value entry. Buttons, empty rows, long text, custom rows, and read only items are skipped. Values store type prefixes so integers, floats, booleans, UTF-8 strings, and colors round trip losslessly:

| Prefix | Type | Example |
| --- | --- | --- |
| b: | CRIMSON_VALUE_BOOL | enabled=b:1 |
| i: | CRIMSON_VALUE_INT | count=i:-3 |
| f: | CRIMSON_VALUE_FLOAT | scale=f:1.25 |
| s: | CRIMSON_VALUE_STRING | name=s:Line one\nLine two |
| c: | CRIMSON_VALUE_COLOR | tint=c:FF8000FF |

Writes happen atomically through a temporary file and swap, preserving comments and keys from unloaded tabs.

## Failed writes and Discard

If the host cannot replace a mod INI, it leaves the edits pending and skips the save callback. Discard restores the last successful snapshot. A successful host write still precedes the mod callback, so a failed callback cannot undo a file the host has already written.

The C++ SDK catches exceptions from OnSave and OnSaveEntries and records them in LastCallbackError(). When the API table includes report_save_failure, the SDK also keeps the save pending. C mods that handle their own persistence can check CRIMSON_API_HAS and call report_save_failure with the registration's user_data from the on_save_config thread before the callback returns. On older hosts, use your mod's own status or log to report a failed write.

The built-in menu previews settings immediately. Enabled mods and radial favorites save independently. The menu confirms a save after the worker writes the requested version. A renderer change triggers a restart notice only after a successful write, even if the menu has already closed.

After a failed write, the worker retries up to twice at five-second intervals. If a retry succeeds, the menu clears the error and completes the requested exit unless you made newer edits. Cancel keeps the menu open and lets the retry continue. Discard cancels a queued retry and restores the last saved settings.

## Enabling & startup restore

In the Latest C++ SDK, calling EnablePersistence() on crimson::App reads stored values during Start(), restores every bound crimson::Setting<T> before UI opens, snapshots them for Discard, and bounds-checks stored numbers. In the Legacy 1.1.0 C++ SDK or C API, call EnableHostPersistence before Register and read stored values via GetStoredBool, GetStoredInt, GetStoredFloat, GetStoredString, GetStoredColor, or get_stored_value.

| Operation | Return | Parameters |
| --- | --- | --- |
| enable_host_persistence | int | const char* mod_id, uint32_t flags |
| get_stored_value | int | mod_id, tab_key, item_key, out_value, text_buffer, text_capacity, out_text_bytes |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Enable host persistence on crimson::App; Start() restores all declared items automatically.
crimson::Setting<int> g_strength{5};
crimson::Setting<std::string> g_greeting{"Welcome"};
crimson::App g_app("example_mod", "Example Mod");

void StartWithPersistence() {
    g_app.EnablePersistence();

    auto sec = g_app.Tab("General", "General").Section("Main", "Main");
    sec.IntSlider("Strength", "Strength", g_strength, 0, 10);
    sec.Text("Greeting", "Greeting", g_greeting, 64);

    if (g_app.Start()) {
        // g_strength.Get() and g_greeting.Get() now hold saved INI values immediately.
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
struct Config {
    int strength = 5;
    std::string greeting = "Welcome";
};

bool LoadSettingsLegacy(crimson::Mod& mod, Config& config) {
    if (!mod.EnableHostPersistence()) return false;
    config.strength = mod.GetStoredInt("General", "Strength", config.strength);
    if (config.strength < 0 || config.strength > 10) config.strength = 5;
    config.greeting = mod.GetStoredString("General", "Greeting", config.greeting);
    return true;
}
```

#### C API

```c
int LoadSettingsC(const CrimsonModMenuApiV1* api, int* out_strength, char* out_greeting, uint32_t cap) {
    if (!api || !CRIMSON_API_HAS(*api, enable_host_persistence) || !CRIMSON_API_HAS(*api, get_stored_value)) {
        return 0;
    }
    if (!api->enable_host_persistence("example_mod", CRIMSON_HOST_PERSISTENCE_DEFAULT)) return 0;

    CrimsonSettingValue val;
    if (api->get_stored_value("example_mod", "General", "Strength", &val, NULL, 0, NULL) == CRIMSON_STORED_VALUE_FOUND &&
        val.type == CRIMSON_VALUE_INT && val.int_val >= 0 && val.int_val <= 10) {
        *out_strength = val.int_val;
    }
    uint32_t needed = 0;
    if (api->get_stored_value("example_mod", "General", "Greeting", &val, out_greeting, cap, &needed) == CRIMSON_STORED_VALUE_FOUND &&
        val.type == CRIMSON_VALUE_STRING) {
        // out_greeting now contains the stored UTF-8 text.
    }
    return 1;
}
```

<!-- sdk-tabs:end -->

## Reset, discard, & compatibility

Restoring defaults writes default values on the next save. Discarding changes reloads tabs and restores persisted values, notifying setting change listeners automatically where runtime values differ. Hosts without host persistence return false from EnableHostPersistence so a mod can fall back to on_save_config when needed.
