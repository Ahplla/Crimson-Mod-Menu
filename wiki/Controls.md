# Control Reference

CrimsonControlType defines 25 controls. Every control is supported across the Latest C++ SDK, the Legacy 1.1.0 C++ SDK, and the C API. Each component below includes its behavior, constraint fields, and an interactive three-tier code example.

## Control catalog

| Identifier | Value | Value type | Purpose and main constraints |
| --- | --- | --- | --- |
| CRIMSON_CONTROL_TOGGLE | 0 | BOOL | Enable or disable a feature |
| CRIMSON_CONTROL_SLIDER | 1 | INT or FLOAT | Adjust within min_value and max_value using step and is_integer |
| CRIMSON_CONTROL_DROPDOWN | 2 | INT | Select an option using its index, starting at zero |
| CRIMSON_CONTROL_KEYBIND | 3 | STRING | Capture a keyboard combination, subject to its binding filter |
| CRIMSON_CONTROL_BUTTON | 4 | NONE | Perform an action using button_text and optional confirmation |
| CRIMSON_CONTROL_TEXT | 5 | STRING | Edit one line with max_length and placeholder |
| CRIMSON_CONTROL_COLOR | 6 | COLOR | Select RGBA components |
| CRIMSON_CONTROL_LONG_TEXT | 7 | NONE | Display description as a multiline explanation |
| CRIMSON_CONTROL_ENUM_BUTTON | 8 | INT | Select an option and expose an action button |
| CRIMSON_CONTROL_NUMBER | 9 | INT or FLOAT | Edit or step a number within its constraints |
| CRIMSON_CONTROL_MULTILINE_TEXT | 10 | STRING | Edit multiple lines with max_length and placeholder |
| CRIMSON_CONTROL_DATE | 11 | STRING | Enter a date in YYYY-MM-DD form |
| CRIMSON_CONTROL_TIME | 12 | STRING | Enter a time in HH:MM:SS form |
| CRIMSON_CONTROL_GAMEPAD_BIND | 13 | STRING | Capture a controller button or combination |
| CRIMSON_CONTROL_CUSTOM_ROW | 14 | NONE | Draw an interactive row with custom_height |
| CRIMSON_CONTROL_EMPTY_ROW | 15 | NONE | Provide an activation row or visual spacing |
| CRIMSON_CONTROL_REORDER_ITEM | 16 | BOOL | Enable an item and expose order_index within order_total |
| CRIMSON_CONTROL_MULTI_SELECT | 17 | INT | Store selected option bits |
| CRIMSON_CONTROL_RANGE_SLIDER | 18 | STRING | Store lower and upper endpoints as low,high |
| CRIMSON_CONTROL_PROGRESS_BAR | 19 | FLOAT | Display progress within min_value and max_value |
| CRIMSON_CONTROL_STATUS_BADGE | 20 | STRING | Display a status label with a semantic tone |
| CRIMSON_CONTROL_TABLE | 21 | NONE | Display column headers and rows of text |
| CRIMSON_CONTROL_FILE_PATH | 22 | STRING | Choose an existing file, folder, or save destination |
| CRIMSON_CONTROL_FONT | 23 | STRING | Choose Auto, Game when enabled, or a system font family |
| CRIMSON_CONTROL_COLOR_RGB | 24 | COLOR | Select RGB components with alpha fixed at 255 |

---

## Toggle (0)

Boolean switch storing CRIMSON_VALUE_BOOL. In the Latest C++ SDK, bind directly to crimson::Setting<bool> or std::atomic<bool>.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Thread-safe boolean state updated automatically on user change, reset, or discard.
crimson::Setting<bool> g_enabled{true};

void AddToggle(crimson::App::SectionBuilder& sec) {
    sec.Toggle("Enabled", "Enable feature", g_enabled)
       .Description("Turns the feature on or off.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeToggleLegacy() {
    return crimson::Toggle("Enabled", "Enable feature", true, "Turns the feature on or off.");
}
```

#### C API

```c
CrimsonModSettingItem MakeToggleC(bool current_val) {
    CrimsonModSettingItem item = {0};
    item.key = "Enabled";
    item.title = "Enable feature";
    item.description = "Turns the feature on or off.";
    item.control_type = CRIMSON_CONTROL_TOGGLE;
    item.default_value.type = CRIMSON_VALUE_BOOL;
    item.default_value.bool_val = 1;
    item.current_value.type = CRIMSON_VALUE_BOOL;
    item.current_value.bool_val = current_val ? 1 : 0;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Slider (1)

Numeric slider supporting both float (CRIMSON_VALUE_FLOAT) and integer (CRIMSON_VALUE_INT with constraints.is_integer set to 1). Uses min_value, max_value, step, and optional printf value_format. Incoming changes are clamped to range automatically by crimson::App.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<float> g_opacity{0.85f};
crimson::Setting<int> g_maxTargets{12};

void AddSliders(crimson::App::SectionBuilder& sec) {
    // Float slider
    sec.Slider("Opacity", "Overlay opacity", g_opacity, 0.0f, 1.0f, 0.05f, "%.2f");

    // Integer slider
    sec.IntSlider("MaxTargets", "Maximum targets", g_maxTargets, 1, 50, 1, "%d");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void FillSlidersLegacy(CrimsonModSettingItem* out_pair) {
    out_pair[0] = crimson::Slider("Opacity", "Overlay opacity", 0.85f, 0.0f, 1.0f, 0.05f, "%.2f");
    out_pair[1] = crimson::IntSlider("MaxTargets", "Maximum targets", 12, 1, 50, 1, "%d");
}
```

#### C API

```c
CrimsonModSettingItem MakeIntSliderC(int current_val) {
    CrimsonModSettingItem item = {0};
    item.key = "MaxTargets";
    item.title = "Maximum targets";
    item.control_type = CRIMSON_CONTROL_SLIDER;
    item.default_value.type = CRIMSON_VALUE_INT;
    item.default_value.int_val = 12;
    item.current_value.type = CRIMSON_VALUE_INT;
    item.current_value.int_val = current_val;
    item.constraints.min_value = 1.0f;
    item.constraints.max_value = 50.0f;
    item.constraints.step = 1.0f;
    item.constraints.is_integer = 1;
    item.constraints.value_format = "%d";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Dropdown (2)

A dropdown stores a zero-based `CRIMSON_VALUE_INT` index. Keep option order stable when localizing the labels. The row arrows still cycle through the complete list.

For 257 through 16,384 options, activating the row opens a [searchable picker](Usage.md#search). Pass the same localized `options` array and `option_count` as for a short list. The host owns a copy of the labels and shares it between menu snapshots. It draws only the visible rows. Filtering never changes the index delivered to `on_setting_changed` or `on_save_config`. Duplicate labels can represent different choices.

Large lists require non-null labels and valid default and current indices. `CRIMSON_DROPDOWN_MAX_OPTIONS` limits the count. The combined UTF-8 label data is limited to 2 MiB excluding NUL terminators (`CRIMSON_DROPDOWN_MAX_LABEL_BYTES`). An invalid list is rejected as a whole. If the list changes while open, reopen the picker to select from the new list.

The settings ABI remains v1. Hosts through 1.6.0 reject counts above 256. Keep a smaller fallback or require a host supporting large dropdowns when publishing a mod. Enum buttons, multi-select masks and other controls retain their existing limits.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<int> g_quality{1};

void AddDropdown(crimson::App::SectionBuilder& sec) {
    sec.Dropdown("Quality", "Quality preset", g_quality, {"Low", "Medium", "High"})
       .Description("Controls render detail.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static const char* const kQualityOptions[] = { "Low", "Medium", "High" };

CrimsonModSettingItem MakeDropdownLegacy() {
    return crimson::Dropdown("Quality", "Quality preset", 1, kQualityOptions, "Controls render detail.");
}
```

#### C API

```c
static const char* const kQualityOptionsC[] = { "Low", "Medium", "High" };

CrimsonModSettingItem MakeDropdownC(int current_idx) {
    CrimsonModSettingItem item = {0};
    item.key = "Quality";
    item.title = "Quality preset";
    item.description = "Controls render detail.";
    item.control_type = CRIMSON_CONTROL_DROPDOWN;
    item.default_value.type = CRIMSON_VALUE_INT;
    item.default_value.int_val = 1;
    item.current_value.type = CRIMSON_VALUE_INT;
    item.current_value.int_val = current_idx;
    item.constraints.options = kQualityOptionsC;
    item.constraints.option_count = 3;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Keybind (3)

Keyboard combination capture storing CRIMSON_VALUE_STRING such as F5 or Ctrl+Shift+K. An empty string clears the binding. Attach .BindingFilter to restrict categories or allow mouse buttons.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_openKey{"F6"};

void AddKeybind(crimson::App::SectionBuilder& sec) {
    sec.Keybind("OpenKey", "Open overlay key", g_openKey)
       .Hotkey("toggle_overlay", [](const CrimsonHotkeyEvent& ev) {
           // Fires automatically on press even before the menu opens
           (void)ev;
       });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeKeybindLegacy() {
    return crimson::Keybind("OpenKey", "Open overlay key", "F6");
}
```

#### C API

```c
CrimsonModSettingItem MakeKeybindC(const char* current_key) {
    CrimsonModSettingItem item = {0};
    item.key = "OpenKey";
    item.title = "Open overlay key";
    item.control_type = CRIMSON_CONTROL_KEYBIND;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "F6";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_key ? current_key : "F6";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Button (4)

Action row storing CRIMSON_VALUE_NONE. Fires on_click when activated. Optional confirm_message opens a native confirmation prompt before invoking the handler.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void AddButton(crimson::App& app, crimson::App::SectionBuilder& sec) {
    sec.Button("ClearCache", "Clear local cache", "Clear", [&app]() {
           app.Toast("Cache cleared.");
       })
       .Confirm("Remove temporary cache files now?", "Confirm Clear", "Clear", "Cancel");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeButtonLegacy() {
    auto item = crimson::Button("ClearCache", "Clear local cache", "Clear");
    item.constraints.confirm_title = "Confirm Clear";
    item.constraints.confirm_message = "Remove temporary cache files now?";
    item.constraints.confirm_yes_text = "Clear";
    item.constraints.confirm_no_text = "Cancel";
    return item;
}
```

#### C API

```c
CrimsonModSettingItem MakeButtonC(void) {
    CrimsonModSettingItem item = {0};
    item.key = "ClearCache";
    item.title = "Clear local cache";
    item.control_type = CRIMSON_CONTROL_BUTTON;
    item.constraints.button_text = "Clear";
    item.constraints.confirm_title = "Confirm Clear";
    item.constraints.confirm_message = "Remove temporary cache files now?";
    item.constraints.confirm_yes_text = "Clear";
    item.constraints.confirm_no_text = "Cancel";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Text (5)

Single line text field storing CRIMSON_VALUE_STRING. Uses max_length (UTF-8 character cap) and optional placeholder.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_profileName{"Default"};

void AddTextInput(crimson::App::SectionBuilder& sec) {
    sec.Text("ProfileName", "Profile name", g_profileName, 48)
       .Placeholder("Enter profile name");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeTextLegacy() {
    auto item = crimson::Text("ProfileName", "Profile name", "Default", 48);
    item.constraints.placeholder = "Enter profile name";
    return item;
}
```

#### C API

```c
CrimsonModSettingItem MakeTextC(const char* current_text) {
    CrimsonModSettingItem item = {0};
    item.key = "ProfileName";
    item.title = "Profile name";
    item.control_type = CRIMSON_CONTROL_TEXT;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "Default";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_text ? current_text : "Default";
    item.constraints.max_length = 48;
    item.constraints.placeholder = "Enter profile name";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Color (6)

RGBA color picker storing CRIMSON_VALUE_COLOR (r, g, b, a channels in 0 to 255).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<CrimsonColorRGBA> g_tint{{215, 175, 95, 220}};

void AddColorPicker(crimson::App::SectionBuilder& sec) {
    sec.Color("HudTint", "HUD tint RGBA", g_tint);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeColorLegacy() {
    return crimson::Color("HudTint", "HUD tint RGBA", CrimsonColorRGBA{215, 175, 95, 220});
}
```

#### C API

```c
CrimsonModSettingItem MakeColorC(CrimsonColorRGBA current_rgba) {
    CrimsonModSettingItem item = {0};
    item.key = "HudTint";
    item.title = "HUD tint RGBA";
    item.control_type = CRIMSON_CONTROL_COLOR;
    item.default_value.type = CRIMSON_VALUE_COLOR;
    item.default_value.color_val = (CrimsonColorRGBA){215, 175, 95, 220};
    item.current_value.type = CRIMSON_VALUE_COLOR;
    item.current_value.color_val = current_rgba;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## LongText (7)

Read-only explanatory paragraph block. Uses description as body copy and stores CRIMSON_VALUE_NONE.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void AddLongText(crimson::App::SectionBuilder& sec) {
    sec.LongText("NotesHeader", "Compatibility Notes",
                 "Custom HUD overlays pause automatically while cutscene mode is active.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeLongTextLegacy() {
    return crimson::LongText(
        "NotesHeader", "Compatibility Notes",
        "Custom HUD overlays pause automatically while cutscene mode is active.");
}
```

#### C API

```c
CrimsonModSettingItem MakeLongTextC(void) {
    CrimsonModSettingItem item = {0};
    item.key = "NotesHeader";
    item.title = "Compatibility Notes";
    item.description = "Custom HUD overlays pause automatically while cutscene mode is active.";
    item.control_type = CRIMSON_CONTROL_LONG_TEXT;
    item.read_only = 1;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## EnumButton (8)

Combined option selector (CRIMSON_VALUE_INT) and action button on one row. Changing the option updates the index via on_setting_changed; pressing the action button fires on_button_clicked.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<int> g_preset{0};

void AddEnumButton(crimson::App& app, crimson::App::SectionBuilder& sec) {
    sec.EnumButton("Preset", "Combat preset", g_preset, {"Balanced", "Aggressive", "Stealth"},
                   "Apply", [&app]() {
                       app.Toast("Preset applied.");
                   });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static const char* const kPresetOptions[] = { "Balanced", "Aggressive", "Stealth" };

CrimsonModSettingItem MakeEnumButtonLegacy() {
    return crimson::EnumButton("Preset", "Combat preset", 0, kPresetOptions, "Apply");
}
```

#### C API

```c
static const char* const kPresetOptionsC[] = { "Balanced", "Aggressive", "Stealth" };

CrimsonModSettingItem MakeEnumButtonC(int current_idx) {
    CrimsonModSettingItem item = {0};
    item.key = "Preset";
    item.title = "Combat preset";
    item.control_type = CRIMSON_CONTROL_ENUM_BUTTON;
    item.default_value.type = CRIMSON_VALUE_INT;
    item.default_value.int_val = 0;
    item.current_value.type = CRIMSON_VALUE_INT;
    item.current_value.int_val = current_idx;
    item.constraints.options = kPresetOptionsC;
    item.constraints.option_count = 3;
    item.constraints.button_text = "Apply";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Number (9)

Numeric stepper and direct keyboard entry supporting float (CRIMSON_VALUE_FLOAT) or integer (CRIMSON_VALUE_INT with is_integer set to 1).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<float> g_timeScale{1.0f};
crimson::Setting<int> g_delayMs{250};

void AddNumberControls(crimson::App::SectionBuilder& sec) {
    sec.Number("TimeScale", "Time scale", g_timeScale, 0.1f, 4.0f, 0.1f, "%.2f");
    sec.IntNumber("DelayMs", "Refresh interval", g_delayMs, 50, 5000, 50, "%d ms");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void FillNumberLegacy(CrimsonModSettingItem* out_pair) {
    out_pair[0] = crimson::Number("TimeScale", "Time scale", 1.0f, 0.1f, 4.0f, 0.1f, false, "%.2f");
    out_pair[1] = crimson::Number("DelayMs", "Refresh interval", 250.0f, 50.0f, 5000.0f, 50.0f, true, "%d ms");
}
```

#### C API

```c
CrimsonModSettingItem MakeIntNumberC(int current_ms) {
    CrimsonModSettingItem item = {0};
    item.key = "DelayMs";
    item.title = "Refresh interval";
    item.control_type = CRIMSON_CONTROL_NUMBER;
    item.default_value.type = CRIMSON_VALUE_INT;
    item.default_value.int_val = 250;
    item.current_value.type = CRIMSON_VALUE_INT;
    item.current_value.int_val = current_ms;
    item.constraints.min_value = 50.0f;
    item.constraints.max_value = 5000.0f;
    item.constraints.step = 50.0f;
    item.constraints.is_integer = 1;
    item.constraints.value_format = "%d ms";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## MultilineText (10)

Multi-line text editor storing CRIMSON_VALUE_STRING with max_length and optional placeholder.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_notes{""};

void AddMultilineText(crimson::App::SectionBuilder& sec) {
    sec.MultilineText("ModNotes", "Session notes", g_notes, 512)
       .Placeholder("Type multi-line notes...");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeMultilineLegacy() {
    auto item = crimson::MultilineText("ModNotes", "Session notes", "", 512);
    item.constraints.placeholder = "Type multi-line notes...";
    return item;
}
```

#### C API

```c
CrimsonModSettingItem MakeMultilineC(const char* current_text) {
    CrimsonModSettingItem item = {0};
    item.key = "ModNotes";
    item.title = "Session notes";
    item.control_type = CRIMSON_CONTROL_MULTILINE_TEXT;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_text ? current_text : "";
    item.constraints.max_length = 512;
    item.constraints.placeholder = "Type multi-line notes...";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Date (11)

Formatted date picker storing YYYY-MM-DD in CRIMSON_VALUE_STRING (max_length fixed to 10).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_targetDate{"2026-06-01"};

void AddDateControl(crimson::App::SectionBuilder& sec) {
    sec.Date("TargetDate", "Schedule date", g_targetDate);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeDateLegacy() {
    return crimson::Date("TargetDate", "Schedule date", "2026-06-01");
}
```

#### C API

```c
CrimsonModSettingItem MakeDateC(const char* current_date) {
    CrimsonModSettingItem item = {0};
    item.key = "TargetDate";
    item.title = "Schedule date";
    item.control_type = CRIMSON_CONTROL_DATE;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "2026-06-01";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_date ? current_date : "2026-06-01";
    item.constraints.max_length = 10;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Time (12)

Formatted time picker storing HH:MM:SS in CRIMSON_VALUE_STRING (max_length fixed to 8).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_dailyReset{"06:00:00"};

void AddTimeControl(crimson::App::SectionBuilder& sec) {
    sec.Time("DailyReset", "Reset time of day", g_dailyReset);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeTimeLegacy() {
    return crimson::Time("DailyReset", "Reset time of day", "06:00:00");
}
```

#### C API

```c
CrimsonModSettingItem MakeTimeC(const char* current_time) {
    CrimsonModSettingItem item = {0};
    item.key = "DailyReset";
    item.title = "Reset time of day";
    item.control_type = CRIMSON_CONTROL_TIME;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "06:00:00";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_time ? current_time : "06:00:00";
    item.constraints.max_length = 8;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## GamepadBind (13)

Controller button and chord capture storing CRIMSON_VALUE_STRING (such as A or LeftShoulder,RightShoulder). An empty string clears the binding.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_padChord{"LeftShoulder,RightShoulder"};

void AddGamepadBind(crimson::App::SectionBuilder& sec) {
    sec.GamepadBind("PadChord", "Controller shortcut", g_padChord);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeGamepadBindLegacy() {
    return crimson::GamepadBind("PadChord", "Controller shortcut", "LeftShoulder,RightShoulder");
}
```

#### C API

```c
CrimsonModSettingItem MakeGamepadBindC(const char* current_pad) {
    CrimsonModSettingItem item = {0};
    item.key = "PadChord";
    item.title = "Controller shortcut";
    item.control_type = CRIMSON_CONTROL_GAMEPAD_BIND;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "LeftShoulder,RightShoulder";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_pad ? current_pad : "LeftShoulder,RightShoulder";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## CustomRow (14)

Mod-drawn row rendered with Direct2D inside the settings list. Uses custom_height in virtual 1080p pixels. Set focusable to true so the row accepts focus and forwards custom row input events; read-only rows display only. Attach .Chart on a CustomRow to render host-managed telemetry charts, or draw custom artwork in .OnRender.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void AddCustomRow(crimson::App::SectionBuilder& sec) {
    sec.CustomRow("PreviewBanner", "Custom Canvas", 80.0f, true)
       .Description("Draws custom Direct2D indicators inside the settings list.")
       .OnRender([](const CrimsonCustomRenderContext& ctx) {
           // Draw inside ctx.left, ctx.top, ctx.right, ctx.bottom
           (void)ctx;
       })
       .OnInput([](const CrimsonCustomInputEvent& ev) {
           (void)ev;
           return false;
       });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeCustomRowLegacy() {
    return crimson::CustomRow("PreviewBanner", "Custom Canvas", 80.0f,
                              "Draws custom Direct2D indicators.", true);
}
```

#### C API

```c
CrimsonModSettingItem MakeCustomRowC(void) {
    CrimsonModSettingItem item = {0};
    item.key = "PreviewBanner";
    item.title = "Custom Canvas";
    item.description = "Draws custom Direct2D indicators.";
    item.control_type = CRIMSON_CONTROL_CUSTOM_ROW;
    item.constraints.custom_height = 80.0f;
    item.read_only = 0; // Set to 0 for focusable input, 1 for display-only
    return item;
}
```

<!-- sdk-tabs:end -->

---

## EmptyRow (15)

Full-width list row without a right-side value widget. When interactive (read_only equals 0), clicking or activating the row invokes on_click or on_item_activated. Setting read_only to 1 turns it into clean visual spacing.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void AddEmptyRow(crimson::App& app, crimson::App::SectionBuilder& sec) {
    sec.EmptyRow("OpenSubPanel", "Open Diagnostics View", [&app]() {
        app.Toast("Diagnostics row activated.");
    });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeEmptyRowLegacy() {
    return crimson::EmptyRow("OpenSubPanel", "Open Diagnostics View", "Click row to inspect diagnostics.");
}
```

#### C API

```c
CrimsonModSettingItem MakeEmptyRowC(void) {
    CrimsonModSettingItem item = {0};
    item.key = "OpenSubPanel";
    item.title = "Open Diagnostics View";
    item.description = "Click row to inspect diagnostics.";
    item.control_type = CRIMSON_CONTROL_EMPTY_ROW;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## ReorderItem (16)

Native ordered entry combining an enable toggle (CRIMSON_VALUE_BOOL) with move up and move down order actions. Supply order_index (zero-based) and order_total, and listen for direction changes in on_item_reordered or move callbacks.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<bool> g_ruleActive{true};

void AddReorderItem(crimson::App::SectionBuilder& sec) {
    sec.ReorderItem("PriorityRule", "Load priority rule", g_ruleActive, 0, 3)
       .Description("Use reorder actions to adjust rule priority.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeReorderItemLegacy() {
    return crimson::ReorderItem("PriorityRule", "Load priority rule", true, 0, 3);
}
```

#### C API

```c
CrimsonModSettingItem MakeReorderItemC(bool enabled, int32_t order_idx, int32_t order_total) {
    CrimsonModSettingItem item = {0};
    item.key = "PriorityRule";
    item.title = "Load priority rule";
    item.control_type = CRIMSON_CONTROL_REORDER_ITEM;
    item.default_value.type = CRIMSON_VALUE_BOOL;
    item.default_value.bool_val = 1;
    item.current_value.type = CRIMSON_VALUE_BOOL;
    item.current_value.bool_val = enabled ? 1 : 0;
    item.constraints.order_index = order_idx;
    item.constraints.order_total = order_total;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## MultiSelect (17)

Bitmask checkbox selector storing CRIMSON_VALUE_INT. Bit index i (1 << i) corresponds to options[i], up to 31 options.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<int> g_channels{5}; // Bits 0 and 2 selected

void AddMultiSelect(crimson::App::SectionBuilder& sec) {
    sec.MultiSelect("Channels", "Active channels", g_channels,
                    {"Audio", "HUD", "Particles", "Subtitles"});
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static const char* const kChannelOpts[] = { "Audio", "HUD", "Particles", "Subtitles" };

CrimsonModSettingItem MakeMultiSelectLegacy() {
    auto item = crimson::Item(CRIMSON_CONTROL_MULTI_SELECT, "Channels", "Active channels", crimson::Value(5));
    item.constraints.options = kChannelOpts;
    item.constraints.option_count = 4;
    return item;
}
```

#### C API

```c
static const char* const kChannelOptsC[] = { "Audio", "HUD", "Particles", "Subtitles" };

CrimsonModSettingItem MakeMultiSelectC(int mask) {
    CrimsonModSettingItem item = {0};
    item.key = "Channels";
    item.title = "Active channels";
    item.control_type = CRIMSON_CONTROL_MULTI_SELECT;
    item.default_value.type = CRIMSON_VALUE_INT;
    item.default_value.int_val = 5;
    item.current_value.type = CRIMSON_VALUE_INT;
    item.current_value.int_val = mask;
    item.constraints.options = kChannelOptsC;
    item.constraints.option_count = 4;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## RangeSlider (18)

Dual-thumb slider storing CRIMSON_VALUE_STRING formatted as "low,high" within min_value and max_value. Supports integer (is_integer set to 1) or float steps.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_spawnRange{"15,65"};

void AddRangeSlider(crimson::App::SectionBuilder& sec) {
    sec.RangeSlider("SpawnRange", "Spawn distance range", g_spawnRange,
                    0.0f, 100.0f, 1.0f, true, "%d m");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeRangeSliderLegacy() {
    auto item = crimson::Item(CRIMSON_CONTROL_RANGE_SLIDER, "SpawnRange",
                              "Spawn distance range", crimson::Value("15,65"));
    item.constraints.min_value = 0.0f;
    item.constraints.max_value = 100.0f;
    item.constraints.step = 1.0f;
    item.constraints.is_integer = 1;
    item.constraints.value_format = "%d m";
    return item;
}
```

#### C API

```c
CrimsonModSettingItem MakeRangeSliderC(const char* current_range) {
    CrimsonModSettingItem item = {0};
    item.key = "SpawnRange";
    item.title = "Spawn distance range";
    item.control_type = CRIMSON_CONTROL_RANGE_SLIDER;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "15,65";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_range ? current_range : "15,65";
    item.constraints.min_value = 0.0f;
    item.constraints.max_value = 100.0f;
    item.constraints.step = 1.0f;
    item.constraints.is_integer = 1;
    item.constraints.value_format = "%d m";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## ProgressBar (19)

Read-only progress indicator storing CRIMSON_VALUE_FLOAT between min_value and max_value. Optional overlay_text overrides the default percentage text, and status_tone sets the fill color (CRIMSON_STATUS_NEUTRAL, CRIMSON_STATUS_OK, CRIMSON_STATUS_WARNING, or CRIMSON_STATUS_ERROR).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void AddAndUpdateProgressBar(crimson::App& app, crimson::App::SectionBuilder& sec) {
    sec.ProgressBar("LoadProgress", "Asset scan", 45.0f, 0.0f, 100.0f, "Scanning...", CRIMSON_STATUS_OK);

    // Push live progress updates later from a worker without rebuilding the tab
    app.UpdateProgressBar("Status", "LoadProgress", 80.0f, "80% complete", CRIMSON_STATUS_OK);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeProgressBarLegacy(float pct, const char* label) {
    auto item = crimson::Item(CRIMSON_CONTROL_PROGRESS_BAR, "LoadProgress", "Asset scan", crimson::Value(pct));
    item.constraints.min_value = 0.0f;
    item.constraints.max_value = 100.0f;
    item.constraints.overlay_text = label;
    item.constraints.status_tone = CRIMSON_STATUS_OK;
    item.read_only = 1;
    return item;
}
```

#### C API

```c
CrimsonModSettingItem MakeProgressBarC(float pct, const char* label) {
    CrimsonModSettingItem item = {0};
    item.key = "LoadProgress";
    item.title = "Asset scan";
    item.control_type = CRIMSON_CONTROL_PROGRESS_BAR;
    item.default_value.type = CRIMSON_VALUE_FLOAT;
    item.default_value.float_val = 0.0f;
    item.current_value.type = CRIMSON_VALUE_FLOAT;
    item.current_value.float_val = pct;
    item.constraints.min_value = 0.0f;
    item.constraints.max_value = 100.0f;
    item.constraints.overlay_text = label;
    item.constraints.status_tone = CRIMSON_STATUS_OK;
    item.read_only = 1;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## StatusBadge (20)

Read-only status pill storing CRIMSON_VALUE_STRING with semantic tone (CRIMSON_STATUS_NEUTRAL, CRIMSON_STATUS_OK, CRIMSON_STATUS_WARNING, CRIMSON_STATUS_ERROR, or CRIMSON_STATUS_PLAIN without a colored dot).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void AddAndUpdateStatusBadge(crimson::App& app, crimson::App::SectionBuilder& sec) {
    sec.StatusBadge("HookState", "Hook status", "Connected", CRIMSON_STATUS_OK);

    // Update badge label and tone at runtime
    app.UpdateStatusBadge("Status", "HookState", "Degraded", CRIMSON_STATUS_WARNING);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeStatusBadgeLegacy(const char* text, CrimsonStatusTone tone) {
    auto item = crimson::Item(CRIMSON_CONTROL_STATUS_BADGE, "HookState", "Hook status", crimson::Value(text));
    item.constraints.status_tone = tone;
    item.read_only = 1;
    return item;
}
```

#### C API

```c
CrimsonModSettingItem MakeStatusBadgeC(const char* text, CrimsonStatusTone tone) {
    CrimsonModSettingItem item = {0};
    item.key = "HookState";
    item.title = "Hook status";
    item.control_type = CRIMSON_CONTROL_STATUS_BADGE;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "Connected";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = text ? text : "Connected";
    item.constraints.status_tone = tone;
    item.read_only = 1;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Table (21)

Read-only multi-column data table storing CRIMSON_VALUE_NONE. Supports up to 8 columns and CRIMSON_TABLE_MAX_ROWS rows supplied as a row-major flat array in C, or nested vectors in the Latest C++ SDK. Use SetTableCellStyles to color individual cells by row and column.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
void AddStyledTable(crimson::App& app, crimson::App::SectionBuilder& sec) {
    sec.Table("HookTable", "Active Hooks",
              {"Target", "Status", "Calls"},
              {{"SwapChain", "OK", "1240"}, {"DamageFn", "Warn", "12"}})
       .CellStyles({
           {0, 1, {49, 186, 126, 255}},
           {1, 1, {249, 213, 152, 255}},
       });

    // Replace rows dynamically later
    app.UpdateTable("Status", "HookTable",
                    {"Target", "Status", "Calls"},
                    {{"SwapChain", "OK", "2480"}});
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static const char* const kTblHeaders[] = { "Target", "Status", "Calls" };
static const char* const kTblCells[]   = { "SwapChain", "OK", "1240", "DamageFn", "Warn", "12" };

CrimsonModSettingItem MakeTableLegacy(crimson::Mod& mod) {
    auto item = crimson::Item(CRIMSON_CONTROL_TABLE, "HookTable", "Active Hooks");
    item.constraints.table_headers = kTblHeaders;
    item.constraints.table_column_count = 3;
    item.constraints.table_cells = kTblCells;
    item.constraints.table_row_count = 2;
    item.read_only = 1;

    const CrimsonTableCellStyle styles[] = {{0, 1, {49, 186, 126, 255}}};
    mod.SetTableCellStyles("Status", "HookTable", styles, 1);
    return item;
}
```

#### C API

```c
static const char* const kTblHeadersC[] = { "Target", "Status", "Calls" };
static const char* const kTblCellsC[]   = { "SwapChain", "OK", "1240", "DamageFn", "Warn", "12" };

CrimsonModSettingItem MakeTableC(const CrimsonModMenuApiV1* api) {
    CrimsonModSettingItem item = {0};
    item.key = "HookTable";
    item.title = "Active Hooks";
    item.control_type = CRIMSON_CONTROL_TABLE;
    item.constraints.table_headers = kTblHeadersC;
    item.constraints.table_column_count = 3;
    item.constraints.table_cells = kTblCellsC;
    item.constraints.table_row_count = 2;
    item.read_only = 1;

    if (api && CRIMSON_API_HAS(*api, set_table_cell_styles)) {
        const CrimsonTableCellStyle styles[] = {{0, 1, {49, 186, 126, 255}}};
        api->set_table_cell_styles("example_mod", "Status", "HookTable", styles, 1);
    }
    return item;
}
```

<!-- sdk-tabs:end -->

---

## FilePath (22)

Native Windows file, folder, and save browser storing CRIMSON_VALUE_STRING. Select CRIMSON_FILE_OPEN (0), CRIMSON_FILE_SELECT_FOLDER (1), or CRIMSON_FILE_SAVE (2), with semicolon-separated extension filters such as .ini;.json and optional initial_directory.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_presetPath{""};
crimson::Setting<std::string> g_exportDir{""};

void AddFilePickers(crimson::App::SectionBuilder& sec) {
    sec.OpenFile("ImportPreset", "Import preset file", g_presetPath, ".ini;.json");
    sec.SelectFolder("ExportDir", "Export directory", g_exportDir);
    sec.SaveFile("SavePreset", "Export preset as", "", ".json", "", 1);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeFilePickerLegacy() {
    auto item = crimson::Item(CRIMSON_CONTROL_FILE_PATH, "ImportPreset", "Import preset file", crimson::Value(""));
    item.constraints.file_dialog_mode = CRIMSON_FILE_OPEN;
    item.constraints.file_filter = ".ini;.json";
    return item;
}
```

#### C API

```c
CrimsonModSettingItem MakeFilePickerC(const char* current_path) {
    CrimsonModSettingItem item = {0};
    item.key = "ImportPreset";
    item.title = "Import preset file";
    item.control_type = CRIMSON_CONTROL_FILE_PATH;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_path ? current_path : "";
    item.constraints.file_dialog_mode = CRIMSON_FILE_OPEN;
    item.constraints.file_filter = ".ini;.json";
    return item;
}
```

<!-- sdk-tabs:end -->

---

## Font (23)

Font family selector storing CRIMSON_VALUE_STRING. Presents Auto and discovered Windows font families, plus Game when constraints.options contains an entry for Game.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<std::string> g_hudFont{"Auto"};

void AddFontPicker(crimson::App::SectionBuilder& sec) {
    sec.Font("HudFont", "HUD font family", g_hudFont, true);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static const char* const kIncludeGameFont[] = { "Game" };

CrimsonModSettingItem MakeFontPickerLegacy() {
    auto item = crimson::Item(CRIMSON_CONTROL_FONT, "HudFont", "HUD font family", crimson::Value("Auto"));
    item.constraints.options = kIncludeGameFont;
    item.constraints.option_count = 1;
    return item;
}
```

#### C API

```c
static const char* const kIncludeGameFontC[] = { "Game" };

CrimsonModSettingItem MakeFontPickerC(const char* current_font) {
    CrimsonModSettingItem item = {0};
    item.key = "HudFont";
    item.title = "HUD font family";
    item.control_type = CRIMSON_CONTROL_FONT;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "Auto";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_font ? current_font : "Auto";
    item.constraints.options = kIncludeGameFontC;
    item.constraints.option_count = 1;
    return item;
}
```

<!-- sdk-tabs:end -->

---

## ColorRgb (24)

Three-channel color picker storing CRIMSON_VALUE_COLOR with alpha fixed to 255. Prefer this control when translucency does not apply to the target property.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
crimson::Setting<CrimsonColorRGBA> g_accent{{235, 195, 120, 255}};

void AddRgbPicker(crimson::App::SectionBuilder& sec) {
    sec.ColorRgb("AccentColor", "Accent color RGB", g_accent);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonModSettingItem MakeRgbPickerLegacy() {
    return crimson::ColorRgb("AccentColor", "Accent color RGB", 235, 195, 120);
}
```

#### C API

```c
CrimsonModSettingItem MakeRgbPickerC(CrimsonColorRGBA current_rgb) {
    CrimsonModSettingItem item = {0};
    current_rgb.a = 255;
    item.key = "AccentColor";
    item.title = "Accent color RGB";
    item.control_type = CRIMSON_CONTROL_COLOR_RGB;
    item.default_value.type = CRIMSON_VALUE_COLOR;
    item.default_value.color_val = (CrimsonColorRGBA){235, 195, 120, 255};
    item.current_value.type = CRIMSON_VALUE_COLOR;
    item.current_value.color_val = current_rgb;
    return item;
}
```

<!-- sdk-tabs:end -->
