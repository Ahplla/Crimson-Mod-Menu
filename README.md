# Crimson Mod Menu
<img src="src/resources/icons/cmm_mod_menu.svg" width="128px">

Crimson Mod Menu brings mod settings, host-managed persistence, managed logging, multi-mod safe hooking, memory scanning, radial shortcuts, custom pages, and game overlays into Crimson Desert through a versioned C API and header-only C++ SDK.

## Public headers and API locations

All public headers live under [include/](include):

| File | Purpose |
| --- | --- |
| [include/crimson_mod_menu_api.h](include/crimson_mod_menu_api.h) | C ABI v1 function table (CrimsonModMenuApiV1), registration structs, managed logging, memory scanner, multi-mod hooks, control types, and CRIMSON_API_HAS feature checks |
| [include/crimson_mod_menu.hpp](include/crimson_mod_menu.hpp) | Header-only C++17+ SDK (crimson::Client, crimson::Mod, crimson::TextEditor, crimson::Item, crimson::Value) |
| [include/crimson_mod_menu_api_query.h](include/crimson_mod_menu_api_query.h) | Host module lookup and CrimsonModMenu_GetApi resolution helpers |
| [include/crimson_mod_menu_enable_api.h](include/crimson_mod_menu_enable_api.h) | Enable switch query and listener helpers |
| [include/crimson_mod_menu_version.h](include/crimson_mod_menu_version.h) | Host product version constants |

A complete working reference mod is available in [tests/sample_mod/sample_mod.cpp](tests/sample_mod/sample_mod.cpp).

## Quickstart

1. Include the header: Add include/ to your include path and include crimson_mod_menu.hpp (or crimson_mod_menu_api.h for pure C).
2. Connect to the host: Wait until CrimsonModMenu.asi is loaded, then call crimson::Client::Connect() (or resolve CrimsonModMenu_GetApi and request CRIMSON_MOD_MENU_API_VERSION_1).
3. Register your mod: Zero-initialize CrimsonModRegistration, set abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION, struct_size = sizeof(CrimsonModRegistration), mod_id, and callbacks. Leave has_homepage = 0 unless you explicitly opt in to the optional introduction tab.
4. Enable host-managed services: Call EnableHostPersistence() for automatic INI saving, ConfigureLog() and LogInfo() for automatic rotated logs, and ScanAndInstallHook() or InstallHook() for multi-mod safe hooks that follow the mod enable switch.
5. Expose settings and react to changes: Return persistent mod-owned arrays from get_tabs and get_tab_content, and update runtime state in on_setting_changed.
6. Shut down cleanly: Close active custom pages or dialogs, stop new host calls, and call Unregister() before unloading. Unregistering automatically flushes managed logs and removes managed hooks.

## Your first mod

The recommended starter uses host-managed persistence, host-managed logging, and a multi-mod safe managed hook out of the box:

```cpp
#include "crimson_mod_menu.hpp"
#include <atomic>
#include <string>

namespace {

crimson::Client g_client;
crimson::Mod g_mod(g_client, "example_mod");
std::atomic<bool> g_feature_enabled{true};

using TargetFn = void(*)(void*, float);
TargetFn g_orig_target = nullptr;
CrimsonHookHandle g_target_hook = 0;

void DetourTarget(void* self, float dt) {
    if (g_feature_enabled.load()) {
        // Apply mod behavior here before or after the original call.
    }
    g_orig_target(self, dt);
}

int GetTabs(const char*, CrimsonModTabList* out_tabs, void*) {
    static const CrimsonModTabDescriptor kTabs[] = {
        { "General", "General" },
    };
    out_tabs->tabs = kTabs;
    out_tabs->tab_count = 1;
    return 1;
}

int GetTabContent(const char*, const char*, CrimsonModTabContent* out_content, void*) {
    static CrimsonModSettingItem kItems[1];
    kItems[0] = crimson::Toggle(
        "FeatureEnabled",
        "Enable feature",
        true,
        "Turn the example gameplay hook on or off."
    );
    kItems[0].current_value = crimson::Value(g_feature_enabled.load());

    static CrimsonModSection kSections[] = {
        { "Main", "Main", kItems, 1 },
    };
    out_content->sections = kSections;
    out_content->section_count = 1;
    return 1;
}

void OnSettingChanged(const char*, const char* item_key, const CrimsonSettingValue* val, void*) {
    if (std::string_view(item_key) == "FeatureEnabled" && val && val->type == CRIMSON_VALUE_BOOL) {
        const bool enabled = val->bool_val != 0;
        g_feature_enabled.store(enabled);
        g_mod.LogInfo(enabled ? "Feature enabled" : "Feature disabled", "settings");
    }
}

} // namespace

void InitExampleMod() {
    if (!g_client.Connect()) return;

    // 1. Configure host-managed logging (default 5-file rotation in host format).
    g_mod.ConfigureLog(5, CRIMSON_LOG_INFO);

    // 2. Enable host-managed INI persistence and restore saved values.
    g_mod.EnableHostPersistence();
    CrimsonSettingValue stored{};
    std::string text;
    if (g_mod.GetStoredValue("General", "FeatureEnabled", stored, text) && stored.type == CRIMSON_VALUE_BOOL) {
        g_feature_enabled.store(stored.bool_val != 0);
    }

    // 3. Register settings UI with Crimson Mod Menu.
    CrimsonModRegistration reg{};
    reg.fallback_name = "Example Mod";
    reg.mod_version = "1.0.0";
    reg.mod_author = "Your Name";
    reg.get_tabs = &GetTabs;
    reg.get_tab_content = &GetTabContent;
    reg.on_setting_changed = &OnSettingChanged;
    if (!g_mod.Register(reg)) {
        g_mod.LogError("Mod registration failed", "lifecycle");
        return;
    }

    // 4. Scan and install a multi-mod safe hook that automatically pauses when the mod is disabled.
    CrimsonScanRequest scan{};
    scan.struct_size = sizeof(scan);
    scan.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    scan.pattern_ida = "48 89 5C 24 ?? 57 48 83 EC 20";
    scan.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | CRIMSON_SCAN_REQUIRE_FUNCTION_START;

    CrimsonHookRequest hook{};
    hook.struct_size = sizeof(hook);
    hook.hook_name = "example_target";
    hook.detour = reinterpret_cast<void*>(&DetourTarget);
    hook.original_out = reinterpret_cast<void**>(&g_orig_target);
    hook.flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD;

    g_target_hook = g_mod.ScanAndInstallHook(scan, hook);
    g_mod.LogInfo(g_target_hook ? "Example mod ready with managed hook" : "Example mod ready without hook", "lifecycle");
}

void ShutdownExampleMod() {
    // Automatically removes managed hooks and flushes managed logs.
    g_mod.Unregister();
}
```

## Documentation roadmap (from simple to advanced)

Full documentation is available online at https://dofo7777.github.io/Crimson-Mod-Menu/wiki/index.html and in [wiki/README.md](wiki/README.md) organized in order from simple to high customization (or preview locally via docsify serve wiki):

1. Player guide: [Installation](wiki/Installation.md), [Usage](wiki/Usage.md), [Configuration](wiki/Configuration.md), [Callback Timeouts](wiki/Callback-Timeouts.md), [Troubleshooting](wiki/Troubleshooting.md)
2. Quickstart and recommended host services: [API Quickstart](wiki/Quickstart.md), [Host Persistence](wiki/Host-Persistence.md), [Managed Logging](wiki/Logging.md), [Hooks and Memory Scanning](wiki/Hooks-and-Scanning.md), [Enabling Mods](wiki/Enabling-Mods.md)
3. Settings and UI controls: [Registration](wiki/Registration.md), [Settings](wiki/Settings.md), [Controls](wiki/Controls.md), [Actions and Layout](wiki/Actions-and-Layout.md), [Bindings](wiki/Bindings.md), [Hotkey Listeners](wiki/Hotkeys.md), [Radial Quick Menu](wiki/Radial-Menu.md), [Tooltips](wiki/Tooltips.md), [Toasts](wiki/Toasts.md), [Dialogs](wiki/Dialogs.md), [Charts](wiki/Charts.md)
4. High customization: [Updates](wiki/Updates.md), [Custom Pages and Rows](wiki/Pages.md), [Overlays](wiki/Overlays.md), [Text and Editors](wiki/Text.md), [Fonts](wiki/Fonts.md), [Audio](wiki/Audio.md), [Localization](wiki/Localization.md), [External INI Workflow](wiki/External-INI.md), [BSX Lua Integration](wiki/BSX-Lua.md)
5. SDK, compatibility, and reference: [C++ Client and Helpers](wiki/Cpp.md), [Examples](wiki/Examples.md), [Safety](wiki/Safety.md), [Versions and Compatibility](wiki/Versions.md), [API Reference](wiki/Reference.md)

## Licensing

The host, the public API headers, the C++ SDK, the sample mod and the Wiki including its usage examples are licensed under the [MIT License](LICENSE). Independent mods may use their own license, including a proprietary license.

Third party notices are provided in [Licenses.txt](Licenses.txt). Audio and other resources extracted from Crimson Desert belong to Pearl Abyss and are excluded from these software licenses. This attribution does not apply to the original custom icons created for this project.
