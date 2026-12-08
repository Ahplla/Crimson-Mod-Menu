# Bindings and Input Filters

Keyboard and gamepad bindings are STRING values. The menu captures user input and returns a readable combination. [Hotkey listeners](Hotkeys.md) let the host watch these values and call the mod automatically, including before the settings page is opened. Mods can also interpret bindings themselves with the C++ helpers.

## Value formats & capture

| Device | Value | Meaning |
| --- | --- | --- |
| Keyboard | F5 | Function key F5 |
| Keyboard | Ctrl+F6 | Ctrl together with F6 |
| Keyboard | Alt+Shift+K | Alt and Shift together with K |
| Gamepad | A | Face button A |
| Gamepad | Back,LeftShoulder | View together with LB |
| Gamepad | LeftTrigger,RightTrigger | Both triggers |

An empty string clears the assignment. CRIMSON_CONTROL_KEYBIND captures keyboard combinations by default, and a filter can opt into mouse buttons. CRIMSON_CONTROL_GAMEPAD_BIND captures controller buttons and triggers.

Esc cancels capture. Delete and Backspace clear a keyboard assignment. These capture actions retain their special roles while a filter is active. The completed value arrives through on_setting_changed with CRIMSON_VALUE_STRING.

Punctuation is captured as a key plus its modifiers. The binding picker uses the active keyboard layout to choose the punctuation icon or text label. For example, on Brazilian ABNT, the same key produces slash alone and question mark with Shift. The two shortcuts are distinct, and the picker shows Shift plus the slash icon for the latter. The keyboard Menu (Application) key saves as Apps, and Menu and Application are accepted aliases. In keyboard bindings it is distinct from Alt and from the controller's Menu button.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Bind both keyboard and controller shortcuts safely to Setting<std::string>.
crimson::Setting<std::string> g_toggleKey{"Ctrl+F5"};
crimson::Setting<std::string> g_padChord{"Back,LeftShoulder"};

void BuildBindingItems(crimson::App& app) {
    auto sec = app.Tab("Input", "Input").Section("Shortcuts", "Shortcuts");
    sec.Keybind("ToggleHud", "HUD toggle key", g_toggleKey);
    sec.GamepadBind("PadToggleHud", "HUD controller chord", g_padChord);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
int BuildBindingItemsLegacy(const char*, const char*, CrimsonModTabContent* out, void*) {
    static thread_local CrimsonModSettingItem items[2];
    static thread_local CrimsonModSection section;
    items[0] = crimson::Keybind("ToggleHud", "HUD toggle key", "Ctrl+F5");
    items[1] = crimson::GamepadBind("PadToggleHud", "HUD controller chord", "Back,LeftShoulder");
    section = { "Shortcuts", "Shortcuts", items, 2 };
    out->sections = &section;
    out->section_count = 1;
    return 1;
}
```

#### C API

```c
int BuildBindingItemsC(const char* tab, const char* lang, CrimsonModTabContent* out, void* user) {
    static CrimsonModSettingItem items[2];
    static CrimsonModSection section;
    (void)tab; (void)lang; (void)user;
    memset(items, 0, sizeof(items));

    items[0].key = "ToggleHud";
    items[0].title = "HUD toggle key";
    items[0].control_type = CRIMSON_CONTROL_KEYBIND;
    items[0].default_value.type = CRIMSON_VALUE_STRING;
    items[0].default_value.str_val = "Ctrl+F5";
    items[0].current_value = items[0].default_value;

    items[1].key = "PadToggleHud";
    items[1].title = "HUD controller chord";
    items[1].control_type = CRIMSON_CONTROL_GAMEPAD_BIND;
    items[1].default_value.type = CRIMSON_VALUE_STRING;
    items[1].default_value.str_val = "Back,LeftShoulder";
    items[1].current_value = items[1].default_value;

    section.key = "Shortcuts";
    section.title = "Shortcuts";
    section.items = items;
    section.item_count = 2;
    out->sections = &section;
    out->section_count = 1;
    return 1;
}
```

<!-- sdk-tabs:end -->

## Category filtering

| Constant | Value | Inputs |
| --- | --- | --- |
| CRIMSON_BIND_LETTERS | 1 | A through Z |
| CRIMSON_BIND_DIGITS | 2 | Main digits and numeric keypad digits |
| CRIMSON_BIND_FUNCTION | 4 | F1 through F24 |
| CRIMSON_BIND_NAVIGATION | 8 | Navigation keys including arrows, paging, Insert, Delete, and Tab |
| CRIMSON_BIND_MODIFIERS | 16 | Modifier keys |
| CRIMSON_BIND_OTHER_KEYS | 32 | Other keyboard keys |
| CRIMSON_BIND_MOUSE | 64 | Mouse buttons |
| CRIMSON_BIND_GAMEPAD | 128 | Controller buttons and triggers |
| CRIMSON_BIND_KEYBOARD | 63 | All keyboard categories |
| CRIMSON_BIND_ALL | 255 | All defined categories |

The default policy includes keyboard and gamepad categories. Keyboard chords are filtered by the main key. Controller chords pass when every member is permitted. A zero categories value permits clearing and cancelling capture while rejecting assignable inputs.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Opt a keybind into mouse buttons alongside letter and digit keys.
void AllowMouseAndAlphaKeys(crimson::App& app, crimson::Setting<std::string>& key) {
    app.Tab("Input", "Input")
       .Section("Aim", "Aiming")
       .Keybind("FocusKey", "Focus button", key)
       .BindingFilter(CRIMSON_BIND_LETTERS | CRIMSON_BIND_DIGITS | CRIMSON_BIND_MOUSE);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void AllowMouseAndAlphaKeysLegacy(crimson::Mod& mod) {
    CrimsonBindingFilter filter{};
    filter.struct_size = sizeof(filter);
    filter.categories = CRIMSON_BIND_LETTERS | CRIMSON_BIND_DIGITS | CRIMSON_BIND_MOUSE;
    mod.SetBindingFilter("Input", "FocusKey", &filter);
}
```

#### C API

```c
void AllowMouseAndAlphaKeysC(const CrimsonModMenuApiV1* api) {
    if (!api || !api->set_binding_filter) return;
    CrimsonBindingFilter filter;
    memset(&filter, 0, sizeof(filter));
    filter.struct_size = sizeof(filter);
    filter.categories = CRIMSON_BIND_LETTERS | CRIMSON_BIND_DIGITS | CRIMSON_BIND_MOUSE;
    api->set_binding_filter("example_mod", "Input", "FocusKey", &filter);
}
```

<!-- sdk-tabs:end -->

## Allow & deny code lists

CrimsonBindingFilter provides fine grained allow and deny lists inside the chosen categories.

| Field | Meaning |
| --- | --- |
| struct_size | At least sizeof(CrimsonBindingFilter) |
| categories | Bitwise combination of allowed categories |
| allow_codes | Optional array of permitted input codes |
| allow_count | Number of permitted codes, up to 256 |
| deny_codes | Optional array of excluded input codes |
| deny_count | Number of excluded codes, up to 256 |

The host copies both arrays when accepting the filter. A positive count requires a valid array pointer. An empty allow list admits all codes in the chosen categories, then the deny list takes precedence. Keyboard and mouse arrays use Win32 virtual key codes. Gamepad arrays use individual XInput button bits, with bit 16 (65536) for LeftTrigger and bit 17 (131072) for RightTrigger. Put each allowed controller member in the array separately.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Allow only F6 or F7 for a keyboard binding, and exclude triggers for a gamepad binding.
void RestrictSpecificInputs(crimson::App& app,
                            crimson::Setting<std::string>& key,
                            crimson::Setting<std::string>& pad) {
    auto sec = app.Tab("Input", "Input").Section("Shortcuts", "Shortcuts");

    sec.Keybind("QuickAction", "Quick action key", key)
       .BindingFilter(CRIMSON_BIND_FUNCTION, { VK_F6, VK_F7 });

    sec.GamepadBind("PadAction", "Controller action", pad)
       .BindingFilter(CRIMSON_BIND_GAMEPAD, {}, { 65536u, 131072u });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void RestrictSpecificInputsLegacy(crimson::Mod& mod) {
    const uint32_t allowKeys[] = { VK_F6, VK_F7 };
    CrimsonBindingFilter keyFilter{};
    keyFilter.struct_size = sizeof(keyFilter);
    keyFilter.categories = CRIMSON_BIND_FUNCTION;
    keyFilter.allow_codes = allowKeys;
    keyFilter.allow_count = 2;
    mod.SetBindingFilter("Input", "QuickAction", &keyFilter);

    const uint32_t denyTriggers[] = { 65536u, 131072u };
    CrimsonBindingFilter padFilter{};
    padFilter.struct_size = sizeof(padFilter);
    padFilter.categories = CRIMSON_BIND_GAMEPAD;
    padFilter.deny_codes = denyTriggers;
    padFilter.deny_count = 2;
    mod.SetBindingFilter("Input", "PadAction", &padFilter);
}
```

#### C API

```c
void RestrictSpecificInputsC(const CrimsonModMenuApiV1* api) {
    if (!api || !api->set_binding_filter) return;
    const uint32_t allow_keys[] = { VK_F6, VK_F7 };
    CrimsonBindingFilter filter;
    memset(&filter, 0, sizeof(filter));
    filter.struct_size = sizeof(filter);
    filter.categories = CRIMSON_BIND_FUNCTION;
    filter.allow_codes = allow_keys;
    filter.allow_count = 2;
    api->set_binding_filter("example_mod", "Input", "QuickAction", &filter);
}
```

<!-- sdk-tabs:end -->

## Removing & scoping filters

| Parameter | Meaning |
| --- | --- |
| mod_id | Registered mod identity |
| tab_key | Specific tab, or null or empty for an item policy across tabs |
| item_key | Target setting key |
| filter | CrimsonBindingFilter descriptor; null removes the policy at this scope |

set_binding_filter returns 1 when the policy is accepted and 0 otherwise. Filters can be registered before a tab's content is loaded and remain active through content refreshes. A policy for a specific tab takes precedence over a wildcard tab policy.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Clear a tab-specific binding restriction at runtime using the underlying Mod helper.
void ClearKeybindFilter(crimson::App& app) {
    app.Mod().SetBindingFilter("Input", "QuickAction", nullptr);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void ClearKeybindFilterLegacy(crimson::Mod& mod) {
    mod.SetBindingFilter("Input", "QuickAction", nullptr);
}
```

#### C API

```c
void ClearKeybindFilterC(const CrimsonModMenuApiV1* api) {
    if (api && api->set_binding_filter) {
        api->set_binding_filter("example_mod", "Input", "QuickAction", NULL);
    }
}
```

<!-- sdk-tabs:end -->

The C++ Binding helpers can parse, serialize, and match these values. See [C++ Client and Helpers](Cpp.md) for the helper names and intended workflow.
