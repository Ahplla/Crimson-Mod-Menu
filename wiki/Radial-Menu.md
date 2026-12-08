# Radial Quick Menu

The wheel contains shortcuts you choose. A new configuration starts empty. Registering a mod adds nothing to the wheel. Each outer page holds up to eight shortcuts. A shortcut can open a mod's quick controls or directly operate one supported control.

## Add shortcuts

1. Hold F6, or RB + View on an Xbox style controller, while the full menu is closed.
2. Choose Add using T, X on the controller, or the clickable prompt. This opens the normal mod menu in selection mode.
3. Navigate the mod list. Use Add to Wheel to add the highlighted mod, or enter the mod and navigate its tabs to a supported control.
4. Use Add to Wheel on that control. Selection mode adds the shortcut without changing the control's value.

The normal mod menu also offers Add to Wheel for eligible selections (automatically switching to Remove from Wheel when the focused item is already on the wheel). Keyboard users can press T and controller users press View. Delete remains assigned to clearing searches.

## Open & navigate

The default trigger is F6, or RB + View. Change these bindings or disable the wheel on Crimson Mod Menu's General page. Point at a mod shortcut and release the trigger to open its controls, or point directly at a control shortcut and release to operate it once.

| Action | Keyboard and mouse | Xbox style controller |
| --- | --- | --- |
| Highlight | Mouse inside the wheel, Up or Down | Either stick, D-pad Up or Down |
| Activate | Left click, F or Enter | A |
| Previous or next page | Q or E, page prompts | LB or RB |
| Adjust highlighted control | A or D, mouse wheel | D-pad Left or Right, LT or RT |
| Move slot (outer wheel) | Z or C | Not bound |
| Return | Right click or Esc | B |
| Close from outer wheel | Esc or trigger again | B or trigger again |

## Eligible controls

| Control | Activation | Adjustment |
| --- | --- | --- |
| Toggle | Switch ON or OFF | A or D, wheel, or directions switch state |
| Button | Run callback; optional toggle or multi-state status | None |
| Keybind or gamepad bind | Trigger bound hotkey listeners | None |
| Dropdown | Select next option | A or D, wheel, or directions step options |
| Enum button | Run button callback for current option | A or D, wheel, or directions change option |
| Slider or number | Increase by one step | A or D, wheel, or directions adjust within bounds |

Hidden controls, hidden sections, read only controls, empty option lists and buttons requiring confirmation stay excluded from the wheel.

## Placement flags for mod authors

Use placement flags to pin priority controls first, hide secondary controls from the wheel, or expose quick-only controls solely inside the wheel.

| Flag | Value | Behavior |
| --- | --- | --- |
| CRIMSON_RADIAL_DEFAULT | 0 | Appears in both menu and Add selection flow |
| CRIMSON_RADIAL_HIDE | 1 | Appears only in the menu |
| CRIMSON_RADIAL_PIN | 2 | Ordered ahead of unpinned controls inside a mod wheel |
| CRIMSON_RADIAL_ONLY | 4 | Appears only in the wheel and Add selection flow |

PIN can combine with HIDE or ONLY. HIDE and ONLY together are invalid.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Pin a primary toggle at the front of the wheel and keep diagnostics menu-only.
void ConfigureRadialPlacement(crimson::App& app, crimson::Setting<bool>& enabled) {
    auto sec = app.Tab("General", "General").Section("Main", "Main");
    sec.Toggle("Enabled", "Enable mod", enabled).Radial(CRIMSON_RADIAL_PIN);
    sec.StatusBadge("Diagnostics", "Diagnostics", "OK").Radial(CRIMSON_RADIAL_HIDE);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool ConfigureRadialPlacementLegacy(crimson::Mod& mod) {
    return mod.SetItemRadial("General", "Enabled", CRIMSON_RADIAL_PIN) &&
           mod.SetItemRadial("General", "Diagnostics", CRIMSON_RADIAL_HIDE);
}
```

#### C API

```c
void ConfigureRadialPlacementC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, set_item_radial)) return;
    api->set_item_radial("example_mod", "General", "Enabled", CRIMSON_RADIAL_PIN);
    api->set_item_radial("example_mod", "General", "Diagnostics", CRIMSON_RADIAL_HIDE);
}
```

<!-- sdk-tabs:end -->

## Stateful buttons & live updates

Buttons, keybinds and gamepad binds can render on the wheel as ON & OFF toggles (CRIMSON_RADIAL_STATE_TOGGLE) or multi-state cyclers (CRIMSON_RADIAL_STATE_MULTI). Use UpdateRadialToggle or UpdateRadialMultiState whenever underlying mod state changes outside menu input so the wheel reflects the new active indicator immediately.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Present a button as a multi-state wheel selector and sync its state at runtime.
void ConfigureStatefulRadialButton(crimson::App& app, int& modeIndex) {
    app.Tab("General", "General")
       .Section("Combat", "Combat")
       .Button("ModeBtn", "Combat Mode", "Cycle", [&app, &modeIndex]() {
           modeIndex = (modeIndex + 1) % 3;
           app.UpdateRadialMultiState("General", "ModeBtn", modeIndex);
       })
       .RadialMultiState({"Balanced", "Aggressive", "Stealth"}, modeIndex, CRIMSON_RADIAL_ONLY);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void ConfigureStatefulRadialButtonLegacy(crimson::Mod& mod, int nextMode) {
    const char* states[] = { "Balanced", "Aggressive", "Stealth" };
    mod.SetItemRadialMultiState("General", "ModeBtn", states, 3, 0, CRIMSON_RADIAL_ONLY);
    mod.SetItemRadialMultiStateIndex("General", "ModeBtn", nextMode);
}
```

#### C API

```c
void ConfigureStatefulRadialButtonC(const CrimsonModMenuApiV1* api, int next_mode) {
    if (!api) return;
    if (CRIMSON_API_HAS(*api, set_item_radial_options)) {
        const char* states[] = { "Balanced", "Aggressive", "Stealth" };
        CrimsonRadialItemOptions opts = {0};
        opts.struct_size = sizeof(opts);
        opts.flags = CRIMSON_RADIAL_ONLY;
        opts.state_mode = CRIMSON_RADIAL_STATE_MULTI;
        opts.states = states;
        opts.state_count = 3;
        opts.active_state = next_mode;
        opts.is_active = -1;
        api->set_item_radial_options("example_mod", "General", "ModeBtn", &opts);
    }
    if (CRIMSON_API_HAS(*api, set_item_radial_state)) {
        api->set_item_radial_state("example_mod", "General", "ModeBtn", -1, next_mode, NULL);
    }
}
```

<!-- sdk-tabs:end -->

## Saving

Discrete changes in the wheel save immediately without requiring a separate save prompt, and a slider drag saves once when it ends. Coordinate radial state cleanup cleanly on unregister. See [Quickstart](Quickstart.md).
