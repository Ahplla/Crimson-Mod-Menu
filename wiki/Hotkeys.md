# Hotkey Listeners

The host can watch keyboard, mouse button, and gamepad bindings and call a mod automatically. Native PlayStation input and XInput use the same binding names. Create on DualSense and Share on DualShock 4 both map to Back. Options maps to Start and Cross maps to A. Native DualShock 4 support starts with Crimson Mod Menu 2.2.0.

A listener can use one or more binding strings, or follow the live value of a keyboard or controller setting. Mods can replace, pause, resume, and remove listeners at runtime.

## Connect & prerequisites

Connect once through the C++ Client or crimson::App. HasHotkeys reports whether the negotiated table provides hotkey operations. Register the mod before adding listeners.

## Binding strings

| String | Meaning |
| --- | --- |
| F6 | Keyboard F6 |
| Keyboard:Ctrl+F6 | Ctrl together with F6 |
| Alt+Shift+K | Alt and Shift together with K |
| Keyboard:MouseX1 | First mouse side button |
| A | Keyboard letter A |
| Gamepad:A | Controller face button A |
| Gamepad:Back,LeftShoulder | View together with LB on one controller |
| Gamepad:LeftTrigger,RightTrigger | Both triggers on one controller |

Names and device prefixes are case insensitive. Keyboard chords use plus signs and controller chords use commas. Unprefixed strings try keyboard interpretation first, then controller interpretation; prefix Gamepad: for ambiguous names such as A, B, X, and Y.

## Setting-bound listeners

Setting listeners follow a CRIMSON_CONTROL_KEYBIND or CRIMSON_CONTROL_GAMEPAD_BIND setting automatically. The host reads that tab before it is ever opened, and updates the listener immediately when the user rebinds the control, imports settings, or restores defaults.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Chain .Hotkey directly onto a Keybind or GamepadBind item; rebinding updates automatically.
crimson::Setting<std::string> g_toggleKey{"F8"};

void AddBoundHotkey(crimson::App& app) {
    app.Tab("Input", "Input")
       .Section("Keys", "Hotkeys")
       .Keybind("ToggleKey", "Toggle feature", g_toggleKey)
       .Hotkey("toggle_hk", [&app](const CrimsonHotkeyEvent& ev) {
           app.Toast("Feature toggled.");
           (void)ev;
       });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static void OnBoundTriggerLegacy(const CrimsonHotkeyEvent*, void* user) {
    auto* count = static_cast<std::atomic<unsigned>*>(user);
    count->fetch_add(1, std::memory_order_relaxed);
}

void AddBoundHotkeyLegacy(crimson::Mod& mod, std::atomic<unsigned>& count) {
    mod.ListenItemHotkey("toggle_hk", "Input", "ToggleKey", &OnBoundTriggerLegacy, &count);
}
```

#### C API

```c
static void OnBoundTriggerC(const CrimsonHotkeyEvent* ev, void* user) {
    (void)ev; (void)user;
}

void AddBoundHotkeyC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, set_hotkey_listener)) return;
    CrimsonHotkeyListener listener = {0};
    listener.struct_size = sizeof(listener);
    listener.tab_key = "Input";
    listener.item_key = "ToggleKey";
    listener.on_triggered = OnBoundTriggerC;
    listener.enabled = 1;
    api->set_hotkey_listener("example_mod", "toggle_hk", &listener);
}
```

<!-- sdk-tabs:end -->

## Standalone & multi-binding listeners

Standalone listeners watch up to 32 explicit alternative bindings (up to 256 bytes per string) on one listener identity. Call set_hotkey_enabled to pause or resume a listener without removing it, or pass a null listener to remove it.

| CrimsonHotkeyListener field | Contract |
| --- | --- |
| struct_size | Exactly sizeof(CrimsonHotkeyListener) |
| bindings | Array of null terminated strings for a standalone listener |
| binding_count | Number of alternatives, 0 through 32 |
| tab_key, item_key | Tab and item identity for setting listeners; null or empty for standalone |
| on_triggered | Required CrimsonHotkeyCallbackFn |
| user_data | Borrowed mod state passed to the callback |
| flags | Reserved; set to 0 |
| enabled | 1 to listen, 0 to pause |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Register a standalone controller chord listener and pause or resume it by ID.
void SetupStandaloneHotkeys(crimson::App& app, bool paused) {
    app.OnHotkey("pad_shortcut", "Gamepad:LeftShoulder,A", [&app](const CrimsonHotkeyEvent& ev) {
        app.Toast("Gamepad shortcut pressed.");
        (void)ev;
    });

    app.Mod().SetHotkeyEnabled("pad_shortcut", !paused);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static void OnStandaloneLegacy(const CrimsonHotkeyEvent*, void*) {}

void SetupStandaloneHotkeysLegacy(crimson::Mod& mod, bool paused) {
    const char* bindings[] = { "Ctrl+F6", "Gamepad:LeftShoulder,A" };
    mod.ListenHotkeys("pad_shortcut", bindings, 2, &OnStandaloneLegacy, nullptr);
    mod.SetHotkeyEnabled("pad_shortcut", !paused);
}
```

#### C API

```c
static void OnStandaloneC(const CrimsonHotkeyEvent* ev, void* user) {
    (void)ev; (void)user;
}

void SetupStandaloneHotkeysC(const CrimsonModMenuApiV1* api, int paused) {
    if (!api || !CRIMSON_API_HAS(*api, set_hotkey_listener)) return;
    const char* bindings[] = { "Ctrl+F6", "Gamepad:LeftShoulder,A" };
    CrimsonHotkeyListener hk = {0};
    hk.struct_size = sizeof(hk);
    hk.bindings = bindings;
    hk.binding_count = 2;
    hk.on_triggered = OnStandaloneC;
    hk.enabled = paused ? 0 : 1;
    api->set_hotkey_listener("example_mod", "pad_shortcut", &hk);
}
```

<!-- sdk-tabs:end -->

## Trigger behavior & callback event

The host samples physical input during game presentation while the game window is foreground and no host overlay (menu, custom page, dialog, file browser, or binding capture) is active. Each binding fires once on press transition without key repeat.

| Event field | Meaning |
| --- | --- |
| struct_size | sizeof(CrimsonHotkeyEvent) |
| mod_id | Owning registered mod |
| listener_id | Listener that triggered |
| binding | Canonical binding with Keyboard: or Gamepad: prefix |
| tab_key | Setting tab, or empty string for standalone listeners |
| item_key | Setting key, or empty string for standalone listeners |
| gamepad_index | 0 through 3 for controllers; CRIMSON_HOTKEY_KEYBOARD_INDEX for keyboard and mouse |

## Lifetime & thread safety

Callbacks run on the game presentation thread and participate in the host callback timeout policy. Keep them brief, copy borrowed strings before returning, never block on a lock held by an unregistering thread, and never register or remove listeners inside DllMain. Unregistering a mod removes all of its listeners cleanly. See [Safety](Safety.md) and [Callback timeouts](Callback-Timeouts.md).
