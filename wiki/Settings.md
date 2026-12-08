# Settings Model

Settings form a hierarchy of tabs, sections, and items. The mod supplies localized presentation and current values through query callbacks or declarative builders. Stable keys connect those descriptions to events and saved data.

## Tabs & sections

| Type | Fields | Meaning |
| --- | --- | --- |
| CrimsonModTabDescriptor | key, title | Stable tab identity and localized label |
| CrimsonModTabList | tabs, tab_count | Array of tab descriptors and element count |
| CrimsonModTabContent | sections, section_count | Array of sections for one tab |
| CrimsonModSection | key, title, items, item_count, collapsible, default_collapsed | Section layout and items array |

Keep item keys unique within a tab. Each tab supports up to 16,384 setting items across up to 16,384 sections. Use concise ASCII keys without equals, brackets, semicolons, hashes, or line breaks, and place localized display text in title fields.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Organize settings into named tabs and sections with stable keys and localized headings.
void BuildTabAndSections(crimson::App& app, crimson::Setting<bool>& enabled, crimson::Setting<float>& scale) {
    auto tab = app.Tab("General", "General").Localized("ger", "Allgemein");

    auto core = tab.Section("Core", "Core Settings").Localized("ger", "Grundeinstellungen");
    core.Toggle("Enabled", "Enable mod", enabled);

    auto visual = tab.Section("Visuals", "Visual Tuning");
    visual.Slider("Scale", "Overlay scale", scale, 0.5f, 2.0f, 0.05f, "%.2f");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
int BuildTabContentLegacy(const char*, const char*, CrimsonModTabContent* out, void*) {
    static thread_local CrimsonModSettingItem items[2];
    static thread_local CrimsonModSection sections[2];
    items[0] = crimson::Toggle("Enabled", "Enable mod", true);
    items[1] = crimson::Slider("Scale", "Overlay scale", 1.0f, 0.5f, 2.0f, 0.05f);
    sections[0] = { "Core", "Core Settings", &items[0], 1, 1, 0 };
    sections[1] = { "Visuals", "Visual Tuning", &items[1], 1, 1, 1 };
    out->sections = sections;
    out->section_count = 2;
    return 1;
}
```

#### C API

```c
int BuildTabContentC(const char* tab, const char* lang, CrimsonModTabContent* out, void* user) {
    static CrimsonModSettingItem item;
    static CrimsonModSection section;
    (void)tab; (void)lang; (void)user;
    memset(&item, 0, sizeof(item));
    item.key = "Enabled";
    item.title = "Enable mod";
    item.control_type = CRIMSON_CONTROL_TOGGLE;
    item.default_value.type = CRIMSON_VALUE_BOOL;
    item.default_value.bool_val = 1;
    item.current_value = item.default_value;

    memset(&section, 0, sizeof(section));
    section.key = "Core";
    section.title = "Core Settings";
    section.items = &item;
    section.item_count = 1;
    section.collapsible = 1;
    out->sections = &section;
    out->section_count = 1;
    return 1;
}
```

<!-- sdk-tabs:end -->

## CrimsonModSettingItem & CrimsonSettingValue

| Field | Meaning |
| --- | --- |
| key | Stable item identity |
| title | Localized row title |
| description | Localized detail text, or body of LONG_TEXT |
| control_type | A CrimsonControlType value from [Controls](Controls.md) |
| default_value | Value used for restoring defaults |
| current_value | Current mod value; CRIMSON_VALUE_NONE selects default_value on load |
| constraints | Control-specific bounds, options, or formatting |
| read_only, hidden, requires_restart | Row flags (0 or 1) |

| Type tag | Numeric value | Payload | Meaning |
| --- | --- | --- | --- |
| CRIMSON_VALUE_NONE | 0 | Empty | Action or unspecified value |
| CRIMSON_VALUE_BOOL | 1 | bool_val | uint8_t boolean |
| CRIMSON_VALUE_INT | 2 | int_val | Signed 32 bit integer |
| CRIMSON_VALUE_FLOAT | 3 | float_val | Single precision number |
| CRIMSON_VALUE_STRING | 4 | str_val | Pointer to UTF 8 text |
| CRIMSON_VALUE_COLOR | 5 | color_val | CrimsonColorRGBA (r, g, b, a) |

## Change events

on_setting_changed receives tab_key, item_key, new_value, and user_data. Check keys and type tag before updating mod state. With crimson::App, bound crimson::Setting<T> variables update automatically with bounds clamping and exception containment, and typed .OnBoolChange, .OnIntChange, .OnFloatChange, .OnStringChange, or .OnColorChange handlers run cleanly when needed.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// React to a typed change while App updates bound Setting<T> automatically.
void BindTypedChangeHandler(crimson::App::SectionBuilder& sec, crimson::Setting<float>& fovScale) {
    sec.Slider("FovScale", "Field of view scale", fovScale, 0.5f, 1.5f, 0.05f)
       .OnFloatChange([](float nextValue) {
           // Apply live camera preview safely; bound setting already clamped to [0.5, 1.5]
           (void)nextValue;
       });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void OnSettingChangedLegacy(const char* tab, const char* key, const CrimsonSettingValue* val, void* user) {
    auto* scale = static_cast<std::atomic<float>*>(user);
    if (!tab || !key || !val || val->type != CRIMSON_VALUE_FLOAT) return;
    if (std::strcmp(tab, "General") == 0 && std::strcmp(key, "FovScale") == 0) {
        scale->store(val->float_val, std::memory_order_release);
    }
}
```

#### C API

```c
void OnSettingChangedC(const char* tab, const char* key, const CrimsonSettingValue* val, void* user) {
    float* out_scale = (float*)user;
    if (!tab || !key || !val || val->type != CRIMSON_VALUE_FLOAT) return;
    if (strcmp(tab, "General") == 0 && strcmp(key, "FovScale") == 0) {
        *out_scale = val->float_val;
    }
}
```

<!-- sdk-tabs:end -->

## Saving & host persistence

on_save_config receives entries, entry_count, and user_data for writable items on loaded tabs, excluding read_only and button rows. Copy entries and merge into complete working state before saving to preserve unloaded tabs, or enable [Host persistence](Host-Persistence.md) so the host writes and reloads INI state automatically.

## Settings that require a restart

Set requires_restart to 1 on any writable setting whose saved value takes effect after restarting the game. The host displays a localized Restart Required dialog once saved changes include at least one marked setting.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<bool> g_startupCache{false};

void BuildRestartSetting(crimson::App& app) {
    app.Tab("General", "General")
       .Section("System", "System")
       .Toggle("StartupCache", "Enable startup cache", g_startupCache)
       .RequiresRestart();
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeRestartSettingLegacy() {
    return crimson::RequiresRestart(
        crimson::Toggle("StartupCache", "Enable startup cache", false));
}
```

#### C API

```c
CrimsonModSettingItem MakeRestartSettingC(void) {
    CrimsonModSettingItem item = {0};
    item.key = "StartupCache";
    item.title = "Enable startup cache";
    item.control_type = CRIMSON_CONTROL_TOGGLE;
    item.default_value.type = CRIMSON_VALUE_BOOL;
    item.default_value.bool_val = 0;
    item.current_value = item.default_value;
    item.requires_restart = 1;
    return item;
}
```

<!-- sdk-tabs:end -->

## Restoring defaults & discarding changes

reset_defaults restores working values for a single tab or all ordinary tabs (when tab_key is null). set_discard_callback restores working memory from the last saved snapshot when the player chooses Discard, returning 1 on success. When using crimson::App, both default restoration and Discard rollback of saved snapshots happen automatically.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// App automatically snapshots saved values on Save & Start and restores them on Discard.
void ConfigureAutoDiscard(crimson::App& app, crimson::Setting<int>& strength) {
    app.EnablePersistence();
    app.Tab("General", "General")
       .Section("Main", "Main")
       .IntSlider("Strength", "Strength", strength, 0, 10);
    app.OnReset([&app](const char* tab) {
        app.LogInfo(tab ? "Reset single tab defaults" : "Reset all defaults");
    });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static int OnDiscardLegacy(const char* const* tabs, uint32_t count, void* user) {
    (void)tabs; (void)count; (void)user;
    // Restore working state from saved snapshot for each tab and return 1.
    return 1;
}

bool RegisterDiscardLegacy(crimson::Mod& mod, void* state) {
    return mod.SetDiscardCallback(&OnDiscardLegacy, state);
}
```

#### C API

```c
static int OnDiscardC(const char* const* tabs, uint32_t count, void* user) {
    (void)tabs; (void)count; (void)user;
    return 1;
}

int RegisterDiscardC(const CrimsonModMenuApiV1* api, void* state) {
    if (!api || !CRIMSON_API_HAS(*api, set_discard_callback)) return 0;
    return api->set_discard_callback("example_mod", &OnDiscardC, state);
}
```

<!-- sdk-tabs:end -->

For explicit mod-owned Apply and Discard bars outside host Save handling, enable SetTabManaged on the tab and follow [External INI workflow](External-INI.md).
