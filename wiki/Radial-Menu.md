# Radial Quick Menu

The wheel contains shortcuts you choose. A new configuration starts empty. Registering a mod adds nothing to the wheel. Each outer page holds up to eight shortcuts. A shortcut can open a mod's quick controls or directly operate one supported control.

## Add shortcuts

1. Hold F6, or RB + View on an Xbox style controller, while the full menu is closed.
2. Choose Add using T, X on the controller, or the clickable prompt. This opens the normal mod menu in selection mode.
3. Navigate the mod list. Use Add to Wheel to add the highlighted mod, or enter the mod and navigate its tabs to a supported control.
4. Use Add to Wheel on that control. Selection mode adds the shortcut without changing the control's value.

The normal mod menu also offers Add to Wheel for eligible selections (automatically switching to Remove from Wheel when the focused item is already on the wheel). Keyboard users can press T. Controller users can press View. Repeated additions keep one copy, and pressing T or View again removes it. Shortcuts retain their order across restarts.

Mod authors choose which controls can appear in the wheel. Controls restricted to the wheel are available in the selection flow. A control excluded from the wheel cannot be added.

Select a shortcut on the outer wheel and use Remove, T on the keyboard or Y on the controller, to remove it. The keyboard key matches the mod menu, where T also toggles a wheel entry: with an entry highlighted the wheel removes it, and with nothing highlighted the same key opens the full menu to add one. Delete on the keyboard no longer removes wheel entries and stays assigned to clearing searches. Removing a shortcut preserves the mod and its setting value.

## Open and navigate

The default trigger is F6, or RB + View. Change these bindings or disable the wheel on Crimson Mod Menu's General page. The full menu shortcut remains F5, or LB + View. Input returns to the game after the closing animation completes.

Point at a mod shortcut and release the trigger to open its controls. The mod wheel then stays open for adjustment. You can also enter a mod while holding the trigger, point at a control, and release to operate it once and close. Releasing over an empty slot closes the wheel without changing a setting. A direct control shortcut operates once when the trigger is released.

| Action | Keyboard and mouse | Xbox style controller |
| --- | --- | --- |
| Highlight | Mouse inside the wheel, Up or Down | Either stick, D-pad Up or Down |
| Activate | Left click, F or Enter | A |
| Previous or next page | Q or E, page prompts | LB or RB |
| Adjust the highlighted control | A or D, mouse wheel | D-pad Left or Right, LT or RT |
| Move forward or backward (outer wheel) | Z or C | Not bound |
| Return | Right click or Esc | B |
| Close from the outer wheel | Esc or the trigger again | B or the trigger again |

The left and right arrow keys take no part in the wheel. A and D adjust the highlighted control and share the combined Adjust prompt used by the settings menu. Z and C move the highlighted shortcut, and the mouse wheel adjusts the same control. On a controller the direction pad and triggers adjust while the stick selects slots.

Paging always changes pages, including when an adjustable control is highlighted. Moving a stick selects a slot without also changing its value. The stick keeps the highlighted slot when centered. After a page or level changes, move the pointer before selecting another control.

## Controls

| Control | Activation | Adjustment |
| --- | --- | --- |
| Toggle | Switch ON or OFF | A or D, the mouse wheel, or the controller's directions and triggers switch state; two dots identify the current state |
| Button | Run its callback; can optionally present ON & OFF or multi-state status | None |
| Keybind or gamepad bind | Trigger bound hotkey listeners | None |
| Dropdown | Select the next option | A or D, the mouse wheel, or the controller's directions and triggers move to the previous or next option |
| Enum button | Run its button callback for the current option | A or D, the mouse wheel, or the controller's directions and triggers change the option without running the button |
| Slider or number | Increase by one step | A or D, the mouse wheel, or the controller's directions and triggers adjust within the bounds, or drag the visible slider |

Sliders retain their declared range and step. Option indicators show the current group of up to ten choices, keeping large option lists inside the control. The center displays the selected name, value and description (up to two lines, truncated with ... if longer). An optional item image uses the same image provided for that control in the full menu.

Activation moves a highlighted control forward by one step. A dropdown wraps from its last option back to its first. A slider or number advances by one step, holds at its maximum, and returns to its minimum only once it is already at that maximum. An enum button runs its button callback for the current option without changing the option, so its options change through the adjustment inputs.

## Saving

Discrete changes in the wheel save immediately without requiring a separate save confirmation prompt, and a slider drag saves once when it ends. Saving does not activate the highlighted control or change the arrangement of slots.

Tabs that manage their own configuration retain their existing saving responsibilities. Restart notices follow the same rules as the full menu.

## Eligible controls

The wheel operates toggles, buttons, keybinds, gamepad binds, dropdowns, enum buttons, sliders and number fields. Hidden controls, hidden sections, read only controls, empty option lists and buttons requiring confirmation remain unavailable. Text editing, colors, tables, files, fonts and custom controls remain accessible through the full menu. A mod shortcut opens its currently eligible controls.

Unavailable shortcuts remain stored so a temporarily missing mod can return with its original shortcut. The wheel checks the mod, tab and item identity again before applying a change. A removed or newly restricted target cannot accidentally operate a different setting.

## Control placement for mod authors

Use Mod::SetItemRadial. It reaches set_item_radial inside the single version 1 function table that Client::Connect negotiates. Each call applies independently to one tab and item of the mod. Product version, API version and registration ABI are separate; this option does not require a registration ABI change.

| Flag | Value | Behavior |
| --- | --- | --- |
| CRIMSON_RADIAL_DEFAULT | 0 | The control appears in the menu and is eligible for user selected wheel shortcuts |
| CRIMSON_RADIAL_HIDE | 1 | The control appears only in the menu |
| CRIMSON_RADIAL_PIN | 2 | Put the control ahead of unpinned controls inside an added mod shortcut |
| CRIMSON_RADIAL_ONLY | 4 | An eligible control appears only in the wheel and in the Add selection flow |

PIN can accompany HIDE or ONLY. HIDE and ONLY together are invalid. Controls the wheel cannot operate keep their menu fallback when marked ONLY. Changing placement grants eligibility; it never adds a shortcut automatically.

No capability check is needed before the call: the client returns false when an older host omits the operation. Hosts without this member retain ordinary menu access. A host with the member can still reject a flag it does not support, so check the return value. False means invalid identifiers, unsupported or conflicting flags, or an unregistered mod; true means accepted. The host copies the identifiers before returning. Placement can be set after registration and before content loads, survives content refreshes and ends when the mod unregisters.

The following helper is intended for a mod that has already connected its client and registered its controls:

```cpp
#include "crimson_mod_menu.hpp"

crimson::Client client;
crimson::Mod mod(client, "my_mod");

bool ConfigureControlPlacement() {
    if (!mod.SetItemRadial("general", "enabled", CRIMSON_RADIAL_DEFAULT)) return false;
    if (!mod.SetItemRadial("general", "diagnostics", CRIMSON_RADIAL_HIDE)) return false;
    if (!mod.SetItemRadial("general", "quick_action", CRIMSON_RADIAL_ONLY)) return false;
    return true;
}
```

## Stateful buttons and hotkey controls

Buttons, keybinds and gamepad binds can be presented as ON & OFF switches or multi-state controls on the wheel using Mod::SetItemRadialOptions, and updated from any thread with Mod::SetItemRadialState. Mod::SetItemRadialToggle and Mod::SetItemRadialMultiState configure the common cases directly.

Use CRIMSON_RADIAL_STATE_TOGGLE to render ON & OFF (or two custom labels) with two selection dots and sector highlight, or CRIMSON_RADIAL_STATE_MULTI with a state label array to render the active state label and selection dots. Call Mod::SetItemRadialState whenever your mod's underlying state changes to update the active index, sector highlight override or status label without rebuilding tabs. Mod::SetItemRadialToggleState and Mod::SetItemRadialMultiStateIndex cover the toggle and multi-state cases. Pass nullptr to Mod::SetItemRadialOptions to restore default native display.

The mod still owns initialization, callback state, configuration loading and saving, and cleanup. Load persisted values before exposing controls, keep callback data alive through unregistration, and perform state changes and error handling in the same callbacks used by the full menu. Registration must succeed before this helper runs. On failure, retain ordinary access and report the unavailable placement to the user through the mod's normal diagnostics. Unregister and wait for callbacks to finish before releasing state or unloading. See [Quickstart](Quickstart.md) for the complete integration workflow.
