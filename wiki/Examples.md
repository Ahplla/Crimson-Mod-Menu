# Mod Author Examples

These C++ examples use the C++ client. Include crimson_mod_menu.hpp, create one crimson::Client, connect it once, and hand that client to every crimson::Mod and crimson::TextEditor you construct. The client negotiates the version 1 table for all features, and each mod object carries its own stable identity into the calls that need one. The examples use C++20 and Windows x64. Standard platform includes are shown where needed.

[BSX Lua Integration](BSX-Lua.md) provides a Safe tier settings panel, a Native menu state monitor, and the shared service workflow for presenting BSX script controls in Crimson Mod Menu.

These purpose written examples use the same MIT License as the rest of the project, and mods built from them keep their own license.

## What the mod author implements

| Responsibility | Required work |
| --- | --- |
| Initialization | Wait for the host, negotiate v1, enable managed logging and host persistence, and register |
| Identity | Choose a stable mod_id and supply display metadata |
| Content | Return valid tabs, sections, items, and localized text with stable storage |
| Gameplay and hooks | Read mod settings and install multi-mod safe hooks using the unified scanner |
| Persistence | Prefer [Host Persistence](Host-Persistence.md) for settings; use custom INI only when needed |
| Reset | Restore the intended defaults and update gameplay state |
| Optional features | Register the callbacks needed for pages, rows, overlays, dialogs, or editors |
| Concurrency | Protect shared data and keep drawing and editor work on the render thread |
| Teardown | Stop new work, release render resources, unregister, finish callbacks, and join workers |

The menu handles presentation, persistence, rotated logs, and hook chaining. The mod owns the gameplay behavior represented by each setting.

## Recommended starter: three integration styles side by side

crimson::App, crimson::Setting, and crimson::ModRunner are recommended for new C++ mods because they encapsulate thread-safe value access, host persistence, rotated logging, callback exception isolation, callback draining on Stop, and loader-lock-safe worker management automatically. The starter keeps a module reference while registered and exports a shutdown function that the loader calls on its control thread outside the loader lock; the DLL unloads only after that call reports a successful TryStop (see [Safety](Safety.md#loader-callbacks--shutdown-coordination)). Legacy 1.1.0 C++ and C starters remain fully supported. Existing C++ and C settings integrations can continue using the same registration calls. For drawing, use [command batches](Overlays.md#submitting-commands) and [independent chart panels](Charts.md).

For focused examples per control or feature, see [Controls](Controls.md), [Settings](Settings.md), [Bindings](Bindings.md), [Hotkey Listeners](Hotkeys.md), [Dialogs](Dialogs.md), [Toasts](Toasts.md), [Charts](Charts.md), [Overlays](Overlays.md), and [Pages](Pages.md).

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
#include "crimson_mod_menu.hpp"
#include <string>

namespace {

crimson::Setting<bool> g_enabled{true};
crimson::Setting<float> g_scale{1.5f};
crimson::App g_app("managed_starter", "Managed Starter", "1.0.0", "Example Author");
crimson::ModRunner g_runner;
std::atomic<bool> g_startupDone{false};
std::atomic<HMODULE> g_registrationRef{nullptr};

using TickFn = void(*)(void*, float);
TickFn g_orig_tick = nullptr;

void DetourTick(void* self, float dt) {
    if (g_enabled.Get() && g_app.IsEnabled()) {
        // Apply gameplay logic safely.
    }
    if (g_orig_tick) g_orig_tick(self, dt);
}

void RunStarter(const std::atomic<bool>& stop_requested) {
    struct FinishStartup {
        ~FinishStartup() { g_startupDone.store(true, std::memory_order_release); }
    } finish;
    if (stop_requested.load(std::memory_order_acquire)) return;

    g_app.Description("Managed starter mod using crimson::App.")
         .LocalizedInfo("zho-cn", "Managed Starter Mod (ZH-CN)", "Uses crimson::App for automatic registration and persistence.")
         .EnableLogging(5, CRIMSON_LOG_INFO)
         .EnablePersistence();

    auto sec = g_app.Tab("General", "General").Section("General", "General");
    sec.Toggle("Enabled", "Enable feature", g_enabled)
       .Description("Stored automatically by Crimson Mod Menu.")
       .Radial()
       .OnBoolChange([](bool on) {
           g_app.LogInfo(on ? "Feature enabled" : "Feature disabled", "settings");
       });
    sec.Slider("Scale", "Scale", g_scale, 0.25f, 5.0f, 0.25f, "%.2fx");

    // ModRunner holds the DLL only until this worker exits. Keep another reference
    // while the host can call back, even if a loader drops its reference early.
    HMODULE held = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&g_app), &held)) return;
    g_registrationRef.store(held);
    if (!g_app.RequireAndStart(crimson::v1::kHostWaitDefault, &stop_requested)) {
        FreeLibrary(g_registrationRef.exchange(nullptr));
        return;
    }

    g_app.ScanAndHook("48 89 5C 24 ?? 57 48 83 EC 20", &DetourTick, &g_orig_tick, "starter_tick");
    g_app.LogInfo("ManagedStarter ready", "lifecycle");
}

} // namespace

// The loader calls this on its control thread, outside callbacks and the loader lock, while it
// still owns a module reference. On FALSE, keep the DLL loaded and retry later.
extern "C" __declspec(dllexport) BOOL ManagedStarter_Shutdown() noexcept {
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
    if (reason == DLL_PROCESS_ATTACH) return g_runner.Attach(module, &RunStarter) ? TRUE : FALSE;
    if (reason == DLL_PROCESS_DETACH) g_runner.Detach(reserved);
    return TRUE;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
#include "crimson_mod_menu.hpp"
#include <atomic>
#include <string>

class ManagedStarterMod {
public:
    bool Start() {
        if (!client_.Connect()) return false;
        mod_.ConfigureLog(5, CRIMSON_LOG_INFO);
        mod_.LogInfo("Starting ManagedStarterMod", "lifecycle");
        mod_.EnableHostPersistence();

        CrimsonSettingValue stored{};
        std::string text;
        if (mod_.GetStoredValue("General", "Enabled", stored, text) && stored.type == CRIMSON_VALUE_BOOL) {
            enabled_.store(stored.bool_val != 0);
        }

        CrimsonModRegistration reg{};
        reg.fallback_name = "Managed Starter";
        reg.mod_version = "1.0.0";
        reg.mod_author = "Example Author";
        reg.user_data = this;
        reg.get_tabs = GetTabs;
        reg.get_tab_content = GetContent;
        reg.on_setting_changed = Changed;
        return mod_.Register(reg);
    }

    void Stop() {
        mod_.Unregister();
    }

private:
    static int GetTabs(const char*, CrimsonModTabList* out, void*) {
        static const CrimsonModTabDescriptor kTabs[] = { { "General", "General" } };
        out->tabs = kTabs;
        out->tab_count = 1;
        return 1;
    }
    static int GetContent(const char*, const char*, CrimsonModTabContent* out, void*) {
        static CrimsonModSettingItem items[1];
        items[0] = crimson::Toggle("Enabled", "Enable feature", true);
        items[0].current_value = crimson::Value(enabled_.load());
        static CrimsonModSection sections[] = { { "General", "General", items, 1 } };
        out->sections = sections;
        out->section_count = 1;
        return 1;
    }
    static void Changed(const char*, const char* item, const CrimsonSettingValue* val, void*) {
        if (item && std::string_view(item) == "Enabled" && val && val->type == CRIMSON_VALUE_BOOL) {
            enabled_.store(val->bool_val != 0);
        }
    }

    crimson::Client client_;
    crimson::Mod mod_{client_, "managed_starter"};
    static inline std::atomic<bool> enabled_{true};
};
```

#### C API

```c
#include "crimson_mod_menu_api.h"
#include "crimson_mod_menu_api_query.h"
#include <string.h>

static volatile long g_enabled = 1;

static int GetTabsC(const char* lang, CrimsonModTabList* out, void* user) {
    static const CrimsonModTabDescriptor kTabs[] = { { "General", "General" } };
    (void)lang; (void)user;
    out->tabs = kTabs;
    out->tab_count = 1;
    return 1;
}

static int GetContentC(const char* tab, const char* lang, CrimsonModTabContent* out, void* user) {
    static CrimsonModSettingItem item;
    static CrimsonModSection section;
    (void)tab; (void)lang; (void)user;
    memset(&item, 0, sizeof(item));
    item.key = "Enabled";
    item.title = "Enable feature";
    item.control_type = CRIMSON_CONTROL_TOGGLE;
    item.default_value.type = CRIMSON_VALUE_BOOL;
    item.default_value.bool_val = 1;
    item.current_value.type = CRIMSON_VALUE_BOOL;
    item.current_value.bool_val = g_enabled ? 1 : 0;

    memset(&section, 0, sizeof(section));
    section.key = "General";
    section.title = "General";
    section.items = &item;
    section.item_count = 1;
    out->sections = &section;
    out->section_count = 1;
    return 1;
}

static void OnChangedC(const char* tab, const char* item, const CrimsonSettingValue* val, void* user) {
    (void)tab; (void)user;
    if (item && strcmp(item, "Enabled") == 0 && val && val->type == CRIMSON_VALUE_BOOL) {
        g_enabled = val->bool_val ? 1 : 0;
    }
}

int StartStarterC(const CrimsonModMenuApiV1* api) {
    CrimsonModRegistration reg;
    memset(&reg, 0, sizeof(reg));
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "managed_starter";
    reg.fallback_name = "Managed Starter";
    reg.get_tabs = GetTabsC;
    reg.get_tab_content = GetContentC;
    reg.on_setting_changed = OnChangedC;
    return api && api->register_mod ? api->register_mod(&reg) : 0;
}
```

<!-- sdk-tabs:end -->

## Example 1. Custom external INI workflow (for custom file formats)

This class exposes an enable toggle and an integer scale. It loads a configuration, applies setting changes to owned state, restores defaults, and saves through a worker. The gameplay integration reads ReadSettings and applies enabled and scale to its own feature.

Start accepts an absolute path in an existing writable directory, such as the mod's configuration directory. Call Start from ordinary initialization after module loading. A false result allows a later connection attempt. The two teardown methods separate registration removal from final callback lifetime coordination.

The full example uses three matching SDK variants in [External INI Workflow](External-INI.md).

Retain the class instance through registration and all active callbacks. Gameplay reads a copy from ReadSettings and uses enabled to gate its feature and scale to size it. LastSaveError exposes the most recent persistence result; surface a failing result through your mod's status view or dialog, and allow the player to retry Save.

For teardown, first stop the mod's other producers and call BeginStop while the host is alive. Keep the instance and module alive until callbacks already dispatched by the host have returned. Then call FinishStopAfterCallbacksComplete from an ordinary worker or lifecycle thread. It drains the pending save and joins the worker. Your mod loader or lifecycle coordinator supplies the callback completion barrier. Unregister alone supplies registration removal, not a completion barrier. See [Safety](Safety.md).

The example maintains live working values. A product that offers rollback on Discard should also maintain committed values and define when queries restore them. For localization, replace the fixed display strings with stable strings selected from lang_code.

## Example 2. Overlay drawing and visibility

Register the owner first. Keep HudState alive while the layer exists and through any active render callback. Create the layer through the mod object, which supplies the identity and the connected table, and draw text through the same client. Set enabled through its atomic when the mod's own setting changes.

The full example uses three matching SDK variants in [Overlays](Overlays.md#submitting-commands).

Each layer call reports its own result, so no capability check is needed: a host without overlay support returns false and the example continues without a HUD. Connect the client once before drawing begins. RemoveHud starts layer cleanup; retain HudState until active drawing has finished.

This is the crimson::Client and crimson::Mod variant of [registering a layer](Overlays.md#registering-a-layer); the crimson::App variant needs no CrimsonOverlayLayer, and the C variant fills a CrimsonDrawLayer. The legacy render target field is always null and old direct drawing entry points are empty compatibility stubs. Update drawing code to submit commands through the current SDK.

Drawing commands also work in a custom row or custom page render callback. Use the virtual coordinates in its render context. Submit before the callback returns, keep any borrowed text and image data alive through submission and handle a failed result. Include only crimson_mod_menu.hpp in mod code to use Client, DrawList and Surface. See [Drawing layers](Overlays.md#submitting-commands).

## Example 3. A custom page with an editor

This page stores text in an owned std::string. Entry creates the editor, rendering commits confirmed text, and exit destroys the editor. Call OpenNotes for a registered owner and retain NotesPage until its exit callback and any active callback have completed.

The full example uses three matching SDK variants in [Custom Pages and Rows](Pages.md) and [Text and Editors](Text.md).

Request the page close through the mod object while the owner is registered so normal exit can release the editor. The editor is destroyed with the page object, which keeps its own handle. Keep committed access on the render thread, or copy it through synchronized mod state for another thread. Queue persistence of the confirmed text using the ownership pattern from Example 1. The exited flag reports callback progress; the lifecycle coordinator still owns the final callback completion barrier. An accepted page request can also be superseded before entry, so track pending requests as part of that coordinator.

## Example 4. A confirmation dialog

The result callback sets an owned flag. A worker can consume that flag to perform the actual operation. Keep ConfirmationState alive through result delivery.

The full example uses three matching SDK variants in [Dialogs](Dialogs.md).

Check the returned handle. A value of zero means the request was rejected. Consume replace_requested with exchange(false) on the worker when implementing a single pending operation. Use a queue keyed by dialog handle when several independent confirmations can be active.

## Example 5. Additional control descriptors

These helpers return populated settings. The label arrays have static lifetime. Supply current_value from saved mod state before returning them in a tab.

The full example uses three matching SDK variants in [Controls](Controls.md).

The author handles Font and ExportPath in on_setting_changed, copies their strings into owned configuration, and handles Export once in on_button_clicked. The file control selects a path; the button queues the actual write. Revalidate the destination immediately before writing.

## Example 6. Game font ownership

Use the current public font metadata query to copy the selected game font family and revision into mod owned state. Refresh the cached family when the revision changes, and fall back to system fonts only when game fonts are unavailable.

The old copy_game_font and game_font_revision slots remain for binary compatibility, return failure on current hosts, and report a rate limited diagnostic. Recompiled source receives deprecation warnings. Do not retain a host font collection or use retired drawing targets. See [Fonts](Fonts.md) for the three versioned metadata examples.

## Example 7. Restrict a shortcut to selected function keys

This policy accepts F6 and F7 as the main keyboard key. Modifier combinations remain available for those main keys. Register the owner first, then apply the policy to the Shortcut item in the General tab.

The full example uses three matching SDK variants in [Hotkey Listeners](Hotkeys.md).

The host copies the allowed array during the call. Define Shortcut as CRIMSON_CONTROL_KEYBIND and persist its resulting STRING value. The mod's gameplay input handler performs the shortcut's action.

## Example 8. Update a status item

Expose an item keyed Connection in the Status tab, then replace it with the complete descriptor below when the state changes. Keep the same current state available to get_tab_content so a refresh preserves the display.

The full example uses three matching SDK variants in [Updates](Updates.md).

An unloaded target can yield 0. Retain the status in owned state and use refresh for a later query when the view becomes relevant.

## Example 9. A custom row with input

The row displays an activation count and increments it on a normalized activation action. The row state is confined to render and input callbacks in this example.

The full example uses three matching SDK variants in [Custom Pages and Rows](Pages.md).

For a dedicated registration, set user_data to the CounterRow instance, on_custom_row_render to DrawCounterRow, and on_custom_row_input to CounterInput. Return MakeCounterRow in the tab content. A mod with several features can place CounterRow inside its main state and forward the callbacks to that member.

## Example 10. Localized metadata

Populate the translation map before registration, then keep it immutable while registered. The callback returns English as its fallback. Apply the same lookup pattern to tabs, item titles, descriptions, and options while retaining stable keys.

The full example uses three matching SDK variants in [Localization](Localization.md).

Register LocalizedInfo as get_mod_info and pass the ModTranslations instance through user_data, or forward it through a member of your main mod state. Each successful query returns a complete pair of name and description pointers with stable lifetime.

## Example 11. A chart in a settings row

The mod owns the sample storage. Create the chart once with the series the row shows, append samples from the producer, and pass a null chart to remove it. Chart colors with zero alpha follow the theme palette, and non-finite samples are stored as gaps.

The full example uses three matching SDK variants in [Charts](Charts.md).

Return a matching item from the tab content so the row exists before the first chart. Replace the whole chart through SetItemChart when the series labels or the scale change, and keep the value array alive while the chart is registered.

## Example 12. A hotkey listener

Listeners use the binding syntax described in [Hotkeys](Hotkeys.md). Register the owner first, then add the listener through the mod object, which supplies the identity and the connected table.

The full example uses three matching SDK variants in [Hotkey Listeners](Hotkeys.md).

ListenItemHotkey follows a keybind setting automatically when the player rebinds it, and ListenHotkeys accepts keyboard and controller alternatives in one call. A failed listener call reports that the connected host lacks hotkey support; the example then keeps the feature reachable from the settings tab. Remove the listener before the owning state is destroyed.
