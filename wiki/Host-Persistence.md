# Host persistence

Host persistence lets the menu store a mod's settings for it. Without it, a mod implements on_save_config, merges the snapshot of loaded tabs into its complete configuration, writes a file, and handles errors itself, as [Settings](Settings.md#saving) describes. With host persistence enabled, the host does all of that and the mod reads its values back with one call at startup.

Both persistence operations are available through Mod: EnableHostPersistence and GetStoredValue. Each returns false on an older host without the capability, so keep your own saving in that case.

## When to use it

Use it when your settings are ordinary menu values and you have no other reason to own the file format. Keep your own on_save_config when the values must live in an existing configuration file, be shared with external tools, or be validated together before they are written. Both can run together: the host saves first, then calls on_save_config if you registered one.

Tabs managed by the mod (SetTabManaged) are never stored by the host, just as they are excluded from the save snapshot.

## Enabling

| Operation | Return | Parameters |
| --- | --- | --- |
| enable_host_persistence | int | const char* mod_id, uint32_t flags |
| get_stored_value | int | const char* mod_id, const char* tab_key, const char* item_key, CrimsonSettingValue* out_value, char* text_buffer, uint32_t text_capacity, uint32_t* out_text_bytes |

Call these helpers on the mod object.

Call EnableHostPersistence once during initialization, preferably before Register. Pass CRIMSON_HOST_PERSISTENCE_DEFAULT (0) as flags; other values are reserved and rejected. It returns true when enabled and false for an invalid identity or unknown flags. The call reads the stored file on the calling thread, so later tab loads only use memory. Enabling lasts until the host unloads and survives unregistering and registering again. Both helpers can be called from ordinary threads outside DllMain.

## What is stored where

Values are written to Bin64\CrimsonModMenu\<mod_id>\<mod_id>.ini, where Bin64 is the game folder that holds the game executable and CrimsonModMenu.asi (for example Bin64\CrimsonModMenu\example_mod\example_mod.ini). The folder is created on the first save and also holds that mod's managed log files and any other files the mod keeps there. A mod_id equal to a Windows device name such as CON or COM1 is stored as ~CON.ini. Folder and file names on Windows ignore case, so two mods whose IDs differ only by case share one folder; keep IDs distinct.

Every tab is one [tab_key] section and every setting is one item_key=value line. The same items as in the save snapshot are stored: writable settings with persistent values. Buttons, empty rows, descriptive text, custom rows, and read only items are skipped. Tab and item keys must follow the key rules from [Settings](Settings.md#tabs-and-sections) (no = [ ] ; # or line breaks, no leading or trailing space); a save with unsupported keys fails and leaves the previous file intact.

Values carry their type:

| Prefix | Type | Example |
| --- | --- | --- |
| b: | CRIMSON_VALUE_BOOL | enabled=b:1 |
| i: | CRIMSON_VALUE_INT | count=i:-3 |
| f: | CRIMSON_VALUE_FLOAT, shortest form that reads back exactly | scale=f:1.25 |
| s: | CRIMSON_VALUE_STRING, UTF 8 | name=s:Line one\nLine two |
| c: | CRIMSON_VALUE_COLOR as RRGGBBAA hexadecimal | tint=c:FF8000FF |

Strings escape a backslash as double backslash, line breaks as \n and \r, a tab as \t, and other control characters, a trailing space and bytes that are not valid UTF 8 as \xHH. Equals signs, semicolons and Unicode text are written as they are.

The file is replaced atomically: the host writes a temporary file, flushes it and moves it over the old one. A missing file is treated as empty. A file that exists but cannot be read (locked, larger than 16 MB, or not valid UTF 8, for example after editing it in another encoding) is never overwritten: saving fails, the mod keeps its unsaved state, and an error is logged. Fix or delete the file and save again. A write exceeding 16 MB also fails and preserves the previous file.

## Saving

On every save the host reads the file again and merges the snapshot into it. Sections of tabs that were not loaded this session, keys the mod no longer shows, and comments are kept. The file is then written, and on_save_config is called if the mod registered one; on_save_config may be null. The save counts as successful only when both succeed. A failure keeps the unsaved state, so the next manual save, save before leaving, or AutoSave tries again. The [restart notice](Settings.md#settings-that-require-a-restart) follows the same rule. Saving runs synchronously on the thread that saves, as on_save_config does.

## Loading and the startup read pattern

Mods need their settings when the game starts, not when the player opens the menu. Read them with GetStoredValue during initialization. It works before Register and before the menu ever opens, whether or not persistence has been enabled yet.

The read reports CRIMSON_STORED_VALUE_FOUND (1) when a value is stored, CRIMSON_STORED_VALUE_MISSING (0) when nothing is stored, the file is missing or unreadable, or an argument is invalid, and CRIMSON_STORED_VALUE_BUFFER_TOO_SMALL (-1) when a string does not fit. GetStoredValue returns true only for a found value, copies a string into the std::string you pass, and repeats an oversized read itself, so no buffer management is needed. The host does not know your controls at this point, so check the type and range of every value before using it, and fall back to your default otherwise.

```cpp
struct Config {
    int strength = 5;
    std::string greeting = "Welcome";
};

bool LoadSettings(crimson::Mod& mod, Config& config) {
    if (!mod.EnableHostPersistence()) return false;
    CrimsonSettingValue value{};
    std::string text;
    if (mod.GetStoredValue("General", "Strength", value, text) &&
        value.type == CRIMSON_VALUE_INT && value.int_val >= 0 && value.int_val <= 10)
        config.strength = value.int_val;
    if (mod.GetStoredValue("General", "Greeting", value, text) &&
        value.type == CRIMSON_VALUE_STRING)
        config.greeting = text;
    return true;
}
```

Config is the mod's owned configuration with validated default strength and greeting values. Initialize a Client and check Connect, construct a Mod with a stable ID, then call LoadSettings before Register. A false result requires either your own save handler or a clear initialization failure. Register content callbacks backed by Config, copy strings in on_setting_changed, and keep that state alive until workers stop and unregister completes. Host persistence writes settings when the menu saves; other mod data remains the mod's responsibility.

crimson::EnableHostPersistence and crimson::GetStoredValue are the same helpers as free functions taking mod_id. They return false on an older host without the capabilities.

When the menu loads a tab, the host replaces each item's current_value with the stored value if that value is valid for the item: same type, inside the control's range, an existing option, the text length and line rules, and an allowed binding. Invalid stored values are ignored and the value from your query stays. For every item whose stored value differs from the value you supplied, the host calls on_setting_changed once, so your runtime state matches the menu. A mod that served its values from the startup read receives no such calls. This happens once per tab and session; refreshes, content updates and language changes preserve unsaved in-memory edits cleanly.

## Reset and discard

Restoring defaults works as before and the next save stores the defaults. When reset_defaults resets tabs that were not loaded yet, the host does not apply their stored values afterwards and removes their sections on the next save, so they come back with the defaults your mod restored. Discarding changes reloads the tabs and applies the stored values again, notifying the mod where they differ from its values.

## Compatibility

Both helpers return false on a host without the capabilities, and such a host can still use your own on_save_config. Persistence starts only after EnableHostPersistence succeeds; otherwise a settings mod needs its own save handler.
