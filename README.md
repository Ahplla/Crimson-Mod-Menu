# Crimson Mod Menu
<img src="src/resources/icons/cmm_mod_menu.svg" width="128px">

Crimson Mod Menu brings mod settings, custom pages, radial shortcuts, and game overlays into Crimson Desert through a versioned C API and header-only C++ SDK.

## Public headers and API locations

All public headers live under [include/](include):

| File | Purpose |
| --- | --- |
| [include/crimson_mod_menu_api.h](include/crimson_mod_menu_api.h) | C ABI v1 function table (CrimsonModMenuApiV1), registration structs, control types, and CRIMSON_API_HAS feature checks |
| [include/crimson_mod_menu.hpp](include/crimson_mod_menu.hpp) | Header-only C++17+ SDK (crimson::Client, crimson::Mod, crimson::TextEditor, crimson::Item, crimson::Value) |
| [include/crimson_mod_menu_api_query.h](include/crimson_mod_menu_api_query.h) | Host module lookup and CrimsonModMenu_GetApi resolution helpers |
| [include/crimson_mod_menu_enable_api.h](include/crimson_mod_menu_enable_api.h) | Enable switch query and listener helpers |
| [include/crimson_mod_menu_version.h](include/crimson_mod_menu_version.h) | Host product version constants |

A complete working reference mod is available in [tests/sample_mod/sample_mod.cpp](tests/sample_mod/sample_mod.cpp).

## Quickstart

1. **Include the header**: Add include/ to your include path and include crimson_mod_menu.hpp (or crimson_mod_menu_api.h for pure C).
2. **Connect to the host**: Wait until CrimsonModMenu.asi is loaded, then call crimson::Client::Connect() (or resolve CrimsonModMenu_GetApi and request CRIMSON_MOD_MENU_API_VERSION_1).
3. **Register your mod**: Zero-initialize CrimsonModRegistration, set abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION, struct_size = sizeof(CrimsonModRegistration), mod_id, and callbacks (get_tabs, get_tab_content, on_setting_changed, on_save_config). Leave has_homepage = 0 unless you explicitly opt in to the optional introduction tab.
4. **Return mod-owned storage**: Keep strings, tab descriptors, section descriptors, and item arrays in persistent mod-owned storage so pointers remain valid while the host reads the query result.
5. **Apply and persist**: Update your mod state in on_setting_changed, keep get_tab_content in sync with that state, and persist configuration in on_save_config (or use host persistence).
6. **Shut down cleanly**: Close any active custom pages or dialogs, stop new host calls, and call Unregister() before releasing mod state or unloading.

## Your first mod

```cpp
#include "crimson_mod_menu.hpp"
#include <atomic>

namespace {

crimson::Client g_client;
crimson::Mod g_mod(g_client, "example_mod");
std::atomic<bool> g_enabled{true};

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
    kItems[0] = crimson::Item(
        CRIMSON_CONTROL_TOGGLE,
        "OverlayEnabled",
        "Enable overlay",
        crimson::Value(g_enabled.load())
    );
    kItems[0].default_value = crimson::Value(true);
    kItems[0].description = "Show the overlay during gameplay.";

    static CrimsonModSection kSections[] = {
        { "Main", "Main", kItems, 1 },
    };
    out_content->sections = kSections;
    out_content->section_count = 1;
    return 1;
}

void OnSettingChanged(const char*, const char* item_key, const CrimsonSettingValue* val, void*) {
    if (std::string_view(item_key) == "OverlayEnabled" && val && val->type == CRIMSON_VALUE_BOOL) {
        g_enabled.store(val->bool_val != 0);
    }
}

void OnSaveConfig(const CrimsonModConfigEntry*, uint32_t, void*) {
    // Persist g_enabled to your mod's INI or JSON file.
}

} // namespace

void InitExampleMod() {
    if (!g_client.Connect()) return;

    CrimsonModRegistration reg{};
    reg.fallback_name = "Example Mod";
    reg.mod_version = "1.0.0";
    reg.mod_author = "Your Name";
    reg.get_tabs = &GetTabs;
    reg.get_tab_content = &GetTabContent;
    reg.on_setting_changed = &OnSettingChanged;
    reg.on_save_config = &OnSaveConfig;
    g_mod.Register(reg);
}

void ShutdownExampleMod() {
    g_mod.Unregister();
}
```

## Documentation

Full documentation lives in [wiki/README.md](wiki/README.md):

- [API Quickstart](wiki/Quickstart.md)
- [Registration](wiki/Registration.md)
- [Controls](wiki/Controls.md)
- [C++ Client and Helpers](wiki/Cpp.md)
- [BSX Lua Integration](wiki/BSX-Lua.md)
- [Radial Quick Menu](wiki/Radial-Menu.md)
- [API Reference](wiki/Reference.md)

## Licensing

The host, the public API headers, the C++ SDK, the sample mod and the Wiki including its usage examples are licensed under the [MIT License](LICENSE). Independent mods may use their own license, including a proprietary license.

Third party notices are provided in [Licenses.txt](Licenses.txt). Audio and other resources extracted from Crimson Desert belong to Pearl Abyss and are excluded from these software licenses. This attribution does not apply to the original custom icons created for this project.
