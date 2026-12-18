# API Quickstart

Crimson Mod Menu uses a C compatible function table alongside a header-only C++ SDK. New C++ mods should use the Latest C++ SDK (crimson::App, crimson::Setting, and crimson::ModRunner), which encapsulates memory safety, callback lifetime draining, thread synchronization, C++ exception containment, value clamping, host persistence, rotated logging, and multi-mod safe hooks automatically. Existing mods built on the Legacy 1.1.0 C++ SDK (crimson::Client and crimson::Mod) or the pure C API continue to work without modification.

For BSX Lua scripts, see [BSX Lua Integration](BSX-Lua.md) and [BSX Lua SDK](BSX-Lua-SDK.md).

The public SDK uses the MIT License. Independent mods keep their own license, including proprietary terms.

## 0. Download & install the SDK from GitHub

1. Clone the [Crimson Mod Menu GitHub repository](https://github.com/dofo7777/Crimson-Mod-Menu) or download the five core header files directly from the [include folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include):
   1. [crimson_mod_menu.hpp](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu.hpp) (header-only C++17+ SDK containing crimson::App, crimson::Setting, crimson::ModRunner, RAII wrappers, crimson::Client, and crimson::Mod)
   2. [crimson_mod_menu_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api.h) (C ABI v1 table CrimsonModMenuApiV1, registration descriptors, controls, logging, scanner, and hook contracts)
   3. [crimson_mod_menu_api_query.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api_query.h) (module lookup and CrimsonModMenu_GetApi query helpers)
   4. [crimson_mod_menu_enable_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_enable_api.h) (mod enable switch helpers)
   5. [crimson_mod_menu_version.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_version.h) (host product version constants)

The C++ SDK includes drawing batches, reusable images and effects. See [drawing layers](Overlays.md).

2. Copy those downloaded files into your mod project's include folder (for example, your_mod\include) and add that folder to your compiler include path. Pure C projects omit crimson_mod_menu.hpp.
3. Do not link against any .lib file. Your mod compiles as a Windows x64 .asi or .dll and resolves CrimsonModMenu.asi dynamically at runtime.
4. For runtime testing, download CrimsonModMenu.asi from [Nexus Mods](https://www.nexusmods.com/crimsondesert/mods/4701), and place both CrimsonModMenu.asi and your built mod .asi inside Crimson Desert\bin64.
5. Complete minimal starter project files are available in the [starter_mod folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/examples/cpp/starter_mod).

| Build target | Language standard | Required files from include folder | Runtime dependency |
| --- | --- | --- | --- |
| Latest C++ SDK (Recommended) | C++17 or C++20, Windows x64 | crimson_mod_menu.hpp plus the 4 .h headers | CrimsonModMenu.asi |
| Legacy 1.1.0 C++ SDK | C++17 or C++20, Windows x64 | crimson_mod_menu.hpp plus the 4 .h headers | CrimsonModMenu.asi |
| Pure C API | C11 or newer, Windows x64 | 4 .h headers (no .hpp required) | CrimsonModMenu.asi |

## 1. Connect, configure services, and register

Wait until CrimsonModMenu.asi is loaded outside DllMain. Never sleep or block inside DllMain because the Windows loader lock prevents other plugins from loading. Stop just as carefully: never call Stop inside DllMain either. Expose a shutdown export that the loader calls on its control thread outside the loader lock, and unload only after it reports a successful TryStop; a FALSE result means keep the DLL loaded and retry later. See [Safety](Safety.md#loader-callbacks--shutdown-coordination).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
#include "crimson_mod_menu.hpp"
#include <string>

// Thread-safe setting containers: safe to read on any game thread while the menu edits them.
crimson::Setting<bool> g_enabled{true};
crimson::Setting<float> g_multiplier{1.5f};

// App owns Client, Mod, descriptor lifetimes, exception guards, and callback draining.
crimson::App g_app("example_mod", "Example Mod", "1.0.0", "Your Name");
crimson::ModRunner g_runner;
std::atomic<bool> g_startupDone{false};
std::atomic<HMODULE> g_registrationRef{nullptr};

void StartModWorker(const std::atomic<bool>& stop_requested) {
    struct FinishStartup {
        ~FinishStartup() { g_startupDone.store(true, std::memory_order_release); }
    } finish;
    if (stop_requested.load(std::memory_order_acquire)) return;

    // Enable host-managed log rotation and automatic INI persistence before Start.
    g_app.Description("Example mod powered by the Latest C++ SDK.")
         .EnableLogging(5, CRIMSON_LOG_INFO)
         .EnablePersistence();

    auto sec = g_app.Tab("General", "General").Section("Main", "Main Settings");
    sec.Toggle("Enabled", "Enable feature", g_enabled)
       .Description("Toggle the mod behavior immediately.")
       .Radial()
       .OnBoolChange([](bool on) {
           g_app.LogInfo(on ? "Feature enabled" : "Feature disabled", "settings");
       });
    sec.Slider("Multiplier", "Effect scale", g_multiplier, 0.25f, 5.0f, 0.25f, "%.2fx");

    // Waits for CrimsonModMenu.asi outside DllMain, prompts if missing, restores saved INI, and registers.
    // ModRunner holds the DLL only until this worker exits, so keep another reference while registered.
    HMODULE held = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&g_app), &held)) return;
    g_registrationRef.store(held);
    if (!g_app.RequireAndStart(crimson::v1::kHostWaitDefault, &stop_requested)) {
        FreeLibrary(g_registrationRef.exchange(nullptr));
        return;
    }
    g_app.LogInfo("Example Mod started", "lifecycle");
}

// The loader calls this on its control thread, outside callbacks and the loader lock, while it
// still owns a module reference. On FALSE, keep the DLL loaded and retry later.
extern "C" __declspec(dllexport) BOOL ExampleMod_Shutdown() noexcept {
    g_runner.Detach(nullptr);
    if (!g_startupDone.load(std::memory_order_acquire)) return FALSE;
    try {
        if (!g_app.TryStop()) return FALSE;
        if (HMODULE held = g_registrationRef.exchange(nullptr)) FreeLibrary(held);
        return TRUE;
    } catch (...) {
        return FALSE;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) return g_runner.Attach(module, &StartModWorker) ? TRUE : FALSE;
    if (reason == DLL_PROCESS_DETACH) g_runner.Detach(reserved);
    return TRUE;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
#include "crimson_mod_menu.hpp"
#include <atomic>
#include <string>
#include <thread>

static crimson::Client g_client;
static crimson::Mod g_mod(g_client, "example_mod");
static std::atomic<bool> g_enabled{true};
static std::atomic<float> g_multiplier{1.5f};
static std::thread g_worker;

static int GetTabs(const char*, CrimsonModTabList* out, void*) {
    static const CrimsonModTabDescriptor kTabs[] = { { "General", "General" } };
    out->tabs = kTabs;
    out->tab_count = 1;
    return 1;
}

static int GetTabContent(const char*, const char*, CrimsonModTabContent* out, void*) {
    static thread_local CrimsonModSettingItem items[2];
    static thread_local CrimsonModSection sections[1];
    items[0] = crimson::Toggle("Enabled", "Enable feature", true);
    items[0].current_value = crimson::Value(g_enabled.load());
    items[1] = crimson::Slider("Multiplier", "Effect scale", 1.5f, 0.25f, 5.0f, 0.25f, "%.2fx");
    items[1].current_value = crimson::Value(g_multiplier.load());
    sections[0] = { "Main", "Main Settings", items, 2 };
    out->sections = sections;
    out->section_count = 1;
    return 1;
}

static void OnSettingChanged(const char*, const char* key, const CrimsonSettingValue* val, void*) {
    if (!key || !val) return;
    if (std::string_view(key) == "Enabled" && val->type == CRIMSON_VALUE_BOOL) {
        g_enabled.store(val->bool_val != 0);
    } else if (std::string_view(key) == "Multiplier" && val->type == CRIMSON_VALUE_FLOAT) {
        g_multiplier.store(val->float_val);
    }
}

void InitLegacyMod() {
    if (!crimson::RequireHost("Example Mod")) return;
    if (!g_client.Connect()) return;

    g_mod.ConfigureLog(5, CRIMSON_LOG_INFO);
    g_mod.EnableHostPersistence();

    CrimsonSettingValue stored{};
    std::string text;
    if (g_mod.GetStoredValue("General", "Enabled", stored, text) && stored.type == CRIMSON_VALUE_BOOL) {
        g_enabled.store(stored.bool_val != 0);
    }
    if (g_mod.GetStoredValue("General", "Multiplier", stored, text) && stored.type == CRIMSON_VALUE_FLOAT) {
        g_multiplier.store(stored.float_val);
    }

    CrimsonModRegistration reg{};
    reg.fallback_name = "Example Mod";
    reg.mod_version = "1.0.0";
    reg.mod_author = "Your Name";
    reg.get_tabs = &GetTabs;
    reg.get_tab_content = &GetTabContent;
    reg.on_setting_changed = &OnSettingChanged;
    g_mod.Register(reg);
}
```

#### C API

```c
#include "crimson_mod_menu_api.h"
#include "crimson_mod_menu_api_query.h"
#include <string.h>

static CrimsonModMenuApiV1 g_api;
static volatile long g_enabled = 1;
static float g_multiplier = 1.5f;

static int GetTabs(const char* lang, CrimsonModTabList* out, void* user) {
    static const CrimsonModTabDescriptor kTabs[] = { { "General", "General" } };
    (void)lang;
    (void)user;
    if (!out) return 0;
    out->tabs = kTabs;
    out->tab_count = 1;
    return 1;
}

static int GetTabContent(const char* tab, const char* lang, CrimsonModTabContent* out, void* user) {
    static CrimsonModSettingItem items[2];
    static CrimsonModSection sections[1];
    (void)tab;
    (void)lang;
    (void)user;
    if (!out) return 0;
    memset(items, 0, sizeof(items));
    items[0].key = "Enabled";
    items[0].title = "Enable feature";
    items[0].control_type = CRIMSON_CONTROL_TOGGLE;
    items[0].default_value.type = CRIMSON_VALUE_BOOL;
    items[0].default_value.bool_val = 1;
    items[0].current_value.type = CRIMSON_VALUE_BOOL;
    items[0].current_value.bool_val = (uint8_t)(g_enabled != 0);

    items[1].key = "Multiplier";
    items[1].title = "Effect scale";
    items[1].control_type = CRIMSON_CONTROL_SLIDER;
    items[1].default_value.type = CRIMSON_VALUE_FLOAT;
    items[1].default_value.float_val = 1.5f;
    items[1].current_value.type = CRIMSON_VALUE_FLOAT;
    items[1].current_value.float_val = g_multiplier;
    items[1].constraints.min_value = 0.25f;
    items[1].constraints.max_value = 5.0f;
    items[1].constraints.step = 0.25f;
    items[1].constraints.value_format = "%.2fx";

    sections[0].key = "Main";
    sections[0].title = "Main Settings";
    sections[0].items = items;
    sections[0].item_count = 2;
    out->sections = sections;
    out->section_count = 1;
    return 1;
}

static void OnSettingChanged(const char* tab, const char* key, const CrimsonSettingValue* val, void* user) {
    (void)tab;
    (void)user;
    if (!key || !val) return;
    if (strcmp(key, "Enabled") == 0 && val->type == CRIMSON_VALUE_BOOL) {
        g_enabled = val->bool_val ? 1 : 0;
    } else if (strcmp(key, "Multiplier") == 0 && val->type == CRIMSON_VALUE_FLOAT) {
        g_multiplier = val->float_val;
    }
}

int StartModC(void) {
    HMODULE host = GetModuleHandleW(L"CrimsonModMenu.asi");
    if (!host) return 0;
    CrimsonModMenuGetApiFn get_api = (CrimsonModMenuGetApiFn)GetProcAddress(host, "CrimsonModMenu_GetApi");
    if (!get_api) return 0;
    memset(&g_api, 0, sizeof(g_api));
    if (!get_api(CRIMSON_MOD_MENU_API_VERSION_1, &g_api, sizeof(g_api))) return 0;
    if (CRIMSON_API_HAS(g_api, configure_mod_log)) {
        CrimsonModLogConfig log_cfg = { sizeof(log_cfg), 5, CRIMSON_LOG_INFO, CRIMSON_MOD_LOG_DEFAULT };
        g_api.configure_mod_log("example_mod", &log_cfg);
    }
    if (CRIMSON_API_HAS(g_api, enable_host_persistence)) {
        g_api.enable_host_persistence("example_mod", CRIMSON_HOST_PERSISTENCE_DEFAULT);
    }

    CrimsonModRegistration reg;
    memset(&reg, 0, sizeof(reg));
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "example_mod";
    reg.fallback_name = "Example Mod";
    reg.mod_version = "1.0.0";
    reg.mod_author = "Your Name";
    reg.get_tabs = &GetTabs;
    reg.get_tab_content = &GetTabContent;
    reg.on_setting_changed = &OnSettingChanged;
    return g_api.register_mod(&reg);
}
```

<!-- sdk-tabs:end -->

## 2. Install multi-mod safe hooks

Route function hooks through Crimson Mod Menu's unified scanner and managed hook engine so multiple mods hooking the same function chain safely and pause automatically when disabled by the player.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Scan uniquely by IDA signature and install a managed hook that pauses when the mod is disabled.
using TickFn = void(*)(void*, float);
TickFn g_orig_tick = nullptr;

void DetourTick(void* self, float dt) {
    if (g_enabled.Get() && g_app.IsEnabled()) {
        // Apply gameplay modification safely.
    }
    if (g_orig_tick) g_orig_tick(self, dt);
}

void InstallGameplayHook() {
    g_app.ScanAndHook("48 89 5C 24 ?? 57 48 83 EC 20", &DetourTick, &g_orig_tick, "example_tick");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
using TickFn = void(*)(void*, float);
static TickFn g_orig_tick = nullptr;
static CrimsonHookHandle g_hook = 0;

void DetourTick(void* self, float dt) {
    if (g_enabled.load() && g_mod.IsEnabled()) {
        // Apply gameplay modification.
    }
    if (g_orig_tick) g_orig_tick(self, dt);
}

void InstallGameplayHookLegacy() {
    CrimsonScanRequest scan{};
    scan.struct_size = sizeof(scan);
    scan.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    scan.pattern_ida = "48 89 5C 24 ?? 57 48 83 EC 20";
    scan.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | CRIMSON_SCAN_REQUIRE_FUNCTION_START;

    CrimsonHookRequest hook{};
    hook.struct_size = sizeof(hook);
    hook.hook_name = "example_tick";
    hook.detour = reinterpret_cast<void*>(&DetourTick);
    hook.original_out = reinterpret_cast<void**>(&g_orig_tick);
    hook.flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD;

    g_hook = g_mod.ScanAndInstallHook(scan, hook);
}
```

#### C API

```c
typedef void (*TickFn)(void*, float);
static TickFn g_orig_tick = NULL;
static CrimsonHookHandle g_hook = 0;

static void DetourTick(void* self, float dt) {
    if (g_enabled && g_api.is_mod_enabled("example_mod")) {
        // Apply gameplay modification.
    }
    if (g_orig_tick) g_orig_tick(self, dt);
}

void InstallGameplayHookC(void) {
    if (!CRIMSON_API_HAS(g_api, scan_and_install_hook)) return;
    CrimsonScanRequest scan;
    memset(&scan, 0, sizeof(scan));
    scan.struct_size = sizeof(scan);
    scan.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    scan.pattern_ida = "48 89 5C 24 ?? 57 48 83 EC 20";
    scan.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | CRIMSON_SCAN_REQUIRE_FUNCTION_START;

    CrimsonHookRequest hook;
    memset(&hook, 0, sizeof(hook));
    hook.struct_size = sizeof(hook);
    hook.hook_name = "example_tick";
    hook.detour = (void*)&DetourTick;
    hook.original_out = (void**)&g_orig_tick;
    hook.flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD;

    g_hook = g_api.scan_and_install_hook("example_mod", &scan, &hook, NULL);
}
```

<!-- sdk-tabs:end -->

## 3. Verify and shut down cleanly

1. Open the menu in game with F5 or LB + View, select your mod, change a setting, save, and restart the game. Confirm host persistence restores the saved value and your rotated log file appears in CrimsonModMenu\<mod_id>.
2. Toggle your mod off in the mod list and verify that hooks flagged with CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD pause cleanly.
3. On unload, stop new host work and unregister outside the loader lock. With crimson::App, calling g_app.TryStop() drains in-flight callbacks, unregisters the mod, removes managed hooks and hotkeys, and flushes managed logs, and it reports whether unloading is safe; a failed stop leaves state ready for retry. Expose a shutdown export that the loader calls on its control thread and unload the DLL only after it returns TRUE, as in the starter above.
