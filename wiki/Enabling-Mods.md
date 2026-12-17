# Enabling and Disabling Mods

Players can turn any registered mod off and on again from the mod list, so mods do not need their own Enabled setting. The choice is stored in CrimsonModMenu.ini and applies again the next time the game starts. Crimson Mod Menu itself cannot be disabled.

## Player use

| Input | Action |
| --- | --- |
| R (keyboard) | Toggle the focused mod |
| Y (Xbox style controller) | Toggle the focused mod |
| Mouse | Click the Enable or Disable key guide while the mod is focused |

The key guide shows Disable for an enabled mod and Enable for a disabled one. A disabled mod is shown dimmed with a Disabled badge, and its settings cannot be opened until it is enabled again. When a mod switches only after restart, toggling before restart lets the player withdraw the pending change.

## What the host stops

While a mod is disabled, Crimson Mod Menu pauses these subsystems automatically:

| Area | Behavior |
| --- | --- |
| Overlay layers | Not drawn; each layer keeps its enabled state and returns when enabled |
| Hotkey listeners | Not dispatched; after enabling, held keys must be released and pressed again |
| Custom pages | Cannot be opened; an open page of the mod closes when disabled |
| Settings pages | Not shown; the mod list offers only the toggle |
| Dialogs | show_dialog returns 0; queued dialogs are cancelled with CRIMSON_DIALOG_CANCELLED |

The host cannot stop code a mod runs independently (such as direct threads or custom hooks outside CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD). Well behaved mods inspect initial enabled state at startup and pause runtime effects on disable.

## Checking initial enabled state

is_mod_enabled reports whether mod_id is currently enabled (1) or disabled (0). For an unregistered mod_id it returns the persisted choice so mods can skip startup initialization before registering. The stored choices are read on the first such query, so a mod that registers during startup already sees the player's saved choice instead of a default enabled state that would change one frame later. A registration adopted at startup keeps the stored choice for the whole session, and re-registering after the player changed it adopts the new one.

| Operation | Return | Parameters | Purpose |
| --- | --- | --- | --- |
| is_mod_enabled | int state | const char* mod_id | 1 enabled, 0 disabled, -1 invalid ID |
| set_enabled_listener | int | mod_id, on_changed, user_data, flags | Set or clear change listener and restart flag |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Check initial enabled state right after App::Start().
bool InitializeModFeatures(crimson::App& app) {
    if (!app.Start()) return false;
    if (!app.IsEnabled()) {
        app.LogInfo("Mod started disabled in menu settings.", "lifecycle");
        return true;
    }
    // Activate gameplay hooks or background loops here.
    return true;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool CheckEnabledLegacy(crimson::Mod& mod) {
    return mod.IsEnabled();
}
```

#### C API

```c
int CheckEnabledC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, is_mod_enabled)) return 1;
    return api->is_mod_enabled("example_mod") != 0;
}
```

<!-- sdk-tabs:end -->

## Detecting host input capture

is_input_captured reports whether Crimson Mod Menu currently owns game input. It returns 1 while the settings menu is open, while the radial quick menu is visible, while one of the host's dialogs is waiting for an answer, and during the closing transition before the menu releases input. It returns 0 once the mod list, wheel and dialogs are all closed.

Use it instead of tracking menu state on your own. A mod that handles raw input, runs a scripted UI, or drives a third party menu should stop consuming input while the query returns 1, so two input owners never act on the same device state in one frame. is_menu_open remains available for integrations that only need the settings menu state.

This query has no typed wrapper, so all SDK forms read the same is_input_captured member from the negotiated table. Keep a fallback to is_menu_open only on hosts where the optional capture query is absent.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
bool ShouldConsumeInput(crimson::App& app) {
    const auto& api = app.Client().Api();
    if (CRIMSON_API_HAS(api, is_input_captured)) return api.is_input_captured() == 0;
    return api.is_menu_open ? api.is_menu_open() == 0 : true;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool ShouldConsumeInput(const crimson::Client& client) {
    const auto& api = client.Api();
    if (CRIMSON_API_HAS(api, is_input_captured)) return api.is_input_captured() == 0;
    return api.is_menu_open ? api.is_menu_open() == 0 : true;
}
```

#### C API

```c
int ShouldConsumeInput(const CrimsonModMenuApiV1* api) {
    if (!api) return 0;
    if (CRIMSON_API_HAS(*api, is_input_captured)) return api->is_input_captured() == 0;
    return api->is_menu_open ? api->is_menu_open() == 0 : 1;
}
```

<!-- sdk-tabs:end -->

## Runtime change listener & restart policy

set_enabled_listener notifies the mod whenever the player toggles it between enabled and disabled. Pass CRIMSON_MOD_ENABLE_DEFAULT (0) to switch live, or CRIMSON_MOD_ENABLE_REQUIRES_RESTART (1) when changes require restarting the game.

| Flag | Value | Meaning |
| --- | --- | --- |
| CRIMSON_MOD_ENABLE_DEFAULT | 0 | The mod can switch while the game runs |
| CRIMSON_MOD_ENABLE_REQUIRES_RESTART | 1 | Toggling stores the choice for next startup without calling listener |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// React to live Enable or Disable toggles in the mod list without manual C trampolines.
std::atomic<bool> g_active{true};

void ConfigureEnableListener(crimson::App& app) {
    app.OnEnabledChanged([&app](bool enabled) {
        g_active.store(enabled, std::memory_order_release);
        app.LogInfo(enabled ? "Mod enabled" : "Mod disabled", "lifecycle");
    }, CRIMSON_MOD_ENABLE_DEFAULT);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static std::atomic<bool> g_activeLegacy{true};

static void OnEnableChangedLegacy(void*, int enabled) {
    g_activeLegacy.store(enabled != 0, std::memory_order_release);
}

void ConfigureEnableListenerLegacy(crimson::Mod& mod) {
    mod.SetEnabledListener(&OnEnableChangedLegacy, nullptr, CRIMSON_MOD_ENABLE_DEFAULT);
}
```

#### C API

```c
static volatile long g_activeC = 1;

static void OnEnableChangedC(void* user, int enabled) {
    (void)user;
    g_activeC = enabled ? 1 : 0;
}

void ConfigureEnableListenerC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, set_enabled_listener)) return;
    api->set_enabled_listener("example_mod", &OnEnableChangedC, NULL, CRIMSON_MOD_ENABLE_DEFAULT);
}
```

<!-- sdk-tabs:end -->

## Configuration storage

Choices are stored in the [Mods] section of CrimsonModMenu.ini, one key per mod_id with 1 for enabled and 0 for disabled. Mods without an entry default to enabled. Restoring host defaults preserves these entries. See [Configuration](Configuration.md) and [Safety](Safety.md).
