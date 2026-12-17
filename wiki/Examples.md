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

crimson::App, crimson::Setting, and crimson::ModRunner are recommended for new C++ mods because they encapsulate thread-safe value access, host persistence, rotated logging, callback exception isolation, callback draining on Stop, and loader-lock-safe worker management automatically. Legacy 1.1.0 C++ and C starters remain fully supported. Existing C++ and C settings integrations can continue using the same registration calls. For drawing, use [command batches](Overlays.md#submitting-commands) and [independent chart panels](Charts.md).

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

using TickFn = void(*)(void*, float);
TickFn g_orig_tick = nullptr;

void DetourTick(void* self, float dt) {
    if (g_enabled.Get() && g_app.IsEnabled()) {
        // Apply gameplay logic safely.
    }
    if (g_orig_tick) g_orig_tick(self, dt);
}

void RunStarter(const std::atomic<bool>& stop_requested) {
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

    if (!g_app.RequireAndStart(crimson::v1::kHostWaitDefault, &stop_requested)) return;

    g_app.ScanAndHook("48 89 5C 24 ?? 57 48 83 EC 20", &DetourTick, &g_orig_tick, "starter_tick");
    g_app.LogInfo("ManagedStarter ready", "lifecycle");
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_runner.Attach(module, &RunStarter);
    } else if (reason == DLL_PROCESS_DETACH) {
        g_runner.Detach(reserved);
        if (reserved == nullptr) g_app.Stop();
    }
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

```cpp
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

class ExampleSettingsMod {
public:
    struct Settings {
        bool enabled = true;
        int scale = 100;
    };

    bool Start(const std::wstring& absolute_config_path) {
        if (worker_.joinable() ||
            !std::filesystem::path(absolute_config_path).is_absolute()) return false;
        // A failed connection leaves the object usable for a later attempt.
        if (!client_.Connect()) return false;
        config_path_ = absolute_config_path;
        working_.enabled = GetPrivateProfileIntW(
            L"Settings", L"Enabled", 1, config_path_.c_str()) != 0;
        working_.scale = std::clamp(static_cast<int>(GetPrivateProfileIntW(
            L"Settings", L"Scale", 100, config_path_.c_str())), 25, 200);
        stopping_ = false;
        save_pending_ = false;
        worker_ = std::thread([this] { SaveWorker(); });

        // Register supplies the ABI, the structure size and the mod identity.
        CrimsonModRegistration reg{};
        reg.fallback_name = "Example Settings";
        reg.mod_version = "1.0.0";
        reg.mod_author = "Example Author";
        reg.user_data = this;
        reg.get_mod_info = GetInfo;
        reg.get_tabs = GetTabs;
        reg.get_tab_content = GetContent;
        reg.on_setting_changed = Changed;
        reg.reset_defaults = Reset;
        reg.on_save_config = Save;
        registered_ = mod_.Register(reg);
        if (!registered_) FinishStopAfterCallbacksComplete();
        return registered_;
    }

    Settings ReadSettings() const {
        std::lock_guard lock(state_mutex_);
        return working_;
    }

    DWORD LastSaveError() const { return last_save_error_.load(); }

    void BeginStop() {
        if (registered_) {
            mod_.Unregister();
            registered_ = false;
        }
    }

    void FinishStopAfterCallbacksComplete() {
        {
            std::lock_guard lock(save_mutex_);
            stopping_ = true;
        }
        save_wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

private:
    static int GetInfo(const char*, CrimsonModInfo* out, void*) {
        if (!out) return 0;
        *out = {"Example Settings", "A toggle and scale for an example feature."};
        return 1;
    }

    static int GetTabs(const char*, CrimsonModTabList* out, void*) {
        static const CrimsonModTabDescriptor tabs[] = {{"General", "General"}};
        if (!out) return 0;
        *out = {tabs, 1};
        return 1;
    }

    static int GetContent(const char* tab, const char*,
                          CrimsonModTabContent* out, void* user) {
        if (!tab || !out || std::strcmp(tab, "General") != 0) return 0;
        auto& self = *static_cast<ExampleSettingsMod*>(user);
        const auto state = self.ReadSettings();
        thread_local CrimsonModSettingItem items[2];
        thread_local CrimsonModSection section;
        items[0] = crimson::Toggle("Enabled", "Enable feature", true);
        items[0].current_value = crimson::Value(state.enabled);
        items[1] = crimson::IntSlider("Scale", "Scale", 100, 25, 200, 5, "%d%%");
        items[1].current_value = crimson::Value(state.scale);
        section = {};
        section.key = "Feature";
        section.title = "Feature";
        section.items = items;
        section.item_count = 2;
        *out = {&section, 1};
        return 1;
    }

    static void Apply(Settings& state, const char* key,
                      const CrimsonSettingValue& value) {
        if (!key) return;
        if (std::strcmp(key, "Enabled") == 0 && value.type == CRIMSON_VALUE_BOOL)
            state.enabled = value.bool_val != 0;
        if (std::strcmp(key, "Scale") == 0 && value.type == CRIMSON_VALUE_INT)
            state.scale = std::clamp(value.int_val, 25, 200);
    }

    static void Changed(const char* tab, const char* key,
                        const CrimsonSettingValue* value, void* user) {
        if (!tab || !value || std::strcmp(tab, "General") != 0) return;
        auto& self = *static_cast<ExampleSettingsMod*>(user);
        std::lock_guard lock(self.state_mutex_);
        Apply(self.working_, key, *value);
    }

    static void Reset(const char* tab, void* user) {
        if (tab && std::strcmp(tab, "General") != 0) return;
        auto& self = *static_cast<ExampleSettingsMod*>(user);
        std::lock_guard lock(self.state_mutex_);
        self.working_ = {};
    }

    static void Save(const CrimsonModConfigEntry* entries,
                     uint32_t count, void* user) {
        auto& self = *static_cast<ExampleSettingsMod*>(user);
        Settings snapshot;
        {
            std::lock_guard lock(self.state_mutex_);
            for (uint32_t i = 0; entries && i < count; ++i) {
                if (entries[i].tab_key &&
                    std::strcmp(entries[i].tab_key, "General") == 0)
                    Apply(self.working_, entries[i].item_key, entries[i].value);
            }
            snapshot = self.working_;
        }
        {
            std::lock_guard lock(self.save_mutex_);
            self.pending_ = snapshot;
            self.save_pending_ = true;
        }
        self.save_wake_.notify_one();
    }

    DWORD WriteSettings(const Settings& state) {
        const auto temporary = config_path_ + L".pending";
        const auto scale = std::to_wstring(state.scale);
        const auto error = [] {
            const DWORD code = GetLastError();
            return code ? code : DWORD{ERROR_WRITE_FAULT};
        };
        if (!WritePrivateProfileStringW(L"Settings", L"Enabled",
            state.enabled ? L"1" : L"0", temporary.c_str())) return error();
        if (!WritePrivateProfileStringW(L"Settings", L"Scale",
            scale.c_str(), temporary.c_str())) return error();
        if (!WritePrivateProfileStringW(nullptr, nullptr, nullptr,
            temporary.c_str())) return error();
        if (!MoveFileExW(temporary.c_str(), config_path_.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return error();
        return ERROR_SUCCESS;
    }

    void SaveWorker() {
        for (;;) {
            Settings snapshot;
            {
                std::unique_lock lock(save_mutex_);
                save_wake_.wait(lock, [this] { return stopping_ || save_pending_; });
                if (!save_pending_ && stopping_) return;
                snapshot = pending_;
                save_pending_ = false;
            }
            try {
                last_save_error_.store(WriteSettings(snapshot));
            } catch (...) {
                last_save_error_.store(ERROR_UNHANDLED_EXCEPTION);
            }
        }
    }

    crimson::Client client_{};
    crimson::Mod mod_{client_, "example_settings"};
    bool registered_ = false;
    mutable std::mutex state_mutex_;
    Settings working_;
    std::wstring config_path_;
    std::mutex save_mutex_;
    std::condition_variable save_wake_;
    Settings pending_;
    bool save_pending_ = false;
    bool stopping_ = false;
    std::thread worker_;
    std::atomic<DWORD> last_save_error_{ERROR_SUCCESS};
};
```

Retain the class instance through registration and all active callbacks. Gameplay reads a copy from ReadSettings and uses enabled to gate its feature and scale to size it. LastSaveError exposes the most recent persistence result; surface a failing result through your mod's status view or dialog, and allow the player to retry Save.

For teardown, first stop the mod's other producers and call BeginStop while the host is alive. Keep the instance and module alive until callbacks already dispatched by the host have returned. Then call FinishStopAfterCallbacksComplete from an ordinary worker or lifecycle thread. It drains the pending save and joins the worker. Your mod loader or lifecycle coordinator supplies the callback completion barrier. Unregister alone supplies registration removal, not a completion barrier. See [Safety](Safety.md).

The example maintains live working values. A product that offers rollback on Discard should also maintain committed values and define when queries restore them. For localization, replace the fixed display strings with stable strings selected from lang_code.

## Example 2. Overlay drawing and visibility

Register the owner first. Keep HudState alive while the layer exists and through any active render callback. Create the layer through the mod object, which supplies the identity and the connected table, and draw text through the same client. Set enabled through its atomic when the mod's own setting changes.

```cpp
#include <atomic>

struct HudState {
    HudState(crimson::Client& client, const char* id) : client(client), mod(client, id) {}
    crimson::Client& client;
    crimson::Mod mod;
    std::atomic<bool> enabled{true};
};

void DrawHud(const char*, const CrimsonOverlayRenderContext* ctx, void* user) {
    auto& state = *static_cast<HudState*>(user);
    if (!ctx || !state.enabled.load()) return;
    CrimsonColorRGBA color{255, 255, 255, 255};
    CrimsonDrawTextParams style{};
    style.font_size = 22;
    style.color = &color;
    style.shadowed = 1;
    state.client.Text("Example HUD ready",
                                32, 32, 400, 48, &style);
}

bool SetHud(HudState& state) {
    CrimsonOverlayLayer layer{};
    layer.fields = CRIMSON_OVERLAY_ALL;
    layer.display_name = "Example HUD";
    layer.on_render = DrawHud;
    layer.user_data = &state;
    layer.z_order = 10;
    layer.enabled = 1;
    return state.mod.SetOverlay("example_hud", &layer);
}

bool SetHudVisible(HudState& state, bool shown) {
    CrimsonOverlayLayer patch{};
    patch.fields = CRIMSON_OVERLAY_ENABLED;
    patch.enabled = shown ? 1 : 0;
    return state.mod.SetOverlay("example_hud", &patch);
}

void RemoveHud(HudState& state) {
    state.mod.SetOverlay("example_hud", nullptr);
}
```

Each layer call reports its own result, so no capability check is needed: a host without overlay support returns false and the example continues without a HUD. Connect the client once before drawing begins. RemoveHud starts layer cleanup; retain HudState until active drawing has finished.

This is the crimson::Client and crimson::Mod variant of [registering a layer](Overlays.md#registering-a-layer); the crimson::App variant needs no CrimsonOverlayLayer, and the C variant fills a CrimsonDrawLayer. Text is submitted through the client, so an unchanged 1.1.0 source that passes ctx->d2d1_render_target to DrawOverlayText compiles and draws the same text. That Direct2D pointer is deprecated and null on a command layer.

Drawing commands also work in a custom row or custom page render callback. Use the virtual coordinates in its render context. Submit before the callback returns, keep any borrowed text and image data alive through submission and handle a failed result. Include only crimson_mod_menu.hpp in mod code to use Client, DrawList and Surface. See [Drawing layers](Overlays.md#submitting-commands).

## Example 3. A custom page with an editor

This page stores text in an owned std::string. Entry creates the editor, rendering commits confirmed text, and exit destroys the editor. Call OpenNotes for a registered owner and retain NotesPage until its exit callback and any active callback have completed.

```cpp
#include <atomic>
#include <memory>
#include <string>
#include <utility>

struct NotesPage {
    NotesPage(crimson::Client& client, const char* id) : client(client), mod(client, id) {}
    crimson::Client& client;
    crimson::Mod mod;
    std::unique_ptr<crimson::TextEditor> editor;
    std::string committed = "Write a note.";
    std::atomic<bool> exited{true};
};

void NotesEnter(const char*, void* user) {
    auto& page = *static_cast<NotesPage*>(user);
    page.exited.store(false);
    page.editor = std::make_unique<crimson::TextEditor>(page.client, page.committed.c_str(), 4096, true);
    if (page.editor) page.editor->Focus();
}

void NotesRender(const char*, const CrimsonCustomRenderContext* ctx, void* user) {
    auto& page = *static_cast<NotesPage*>(user);
    if (!ctx || !page.editor) return;
    const CrimsonTextEditorStyle style = crimson::TextEditor::DefaultStyle(page.client);
    const uint32_t result = page.editor->Draw(ctx->left, ctx->top, ctx->right - ctx->left, ctx->bottom - ctx->top, &style);
    if (result & CRIMSON_EDITOR_COMMITTED) {
        // An empty committed read keeps the previous text.
        std::string text = page.editor->GetText();
        if (!text.empty()) page.committed = std::move(text);
    }
}

void NotesExit(const char*, void* user) {
    auto& page = *static_cast<NotesPage*>(user);
    page.editor.reset();
    page.exited.store(true);
}

bool OpenNotes(NotesPage& page) {
    page.exited.store(false);
    CrimsonModCustomPageCallbacks callbacks{};
    callbacks.on_enter = NotesEnter;
    callbacks.on_render = NotesRender;
    callbacks.on_exit = NotesExit;
    const bool accepted = page.mod.OpenPage("notes", callbacks, &page);
    if (!accepted) page.exited.store(true);
    return accepted;
}
```

Request the page close through the mod object while the owner is registered so normal exit can release the editor. The editor is destroyed with the page object, which keeps its own handle. Keep committed access on the render thread, or copy it through synchronized mod state for another thread. Queue persistence of the confirmed text using the ownership pattern from Example 1. The exited flag reports callback progress; the lifecycle coordinator still owns the final callback completion barrier. An accepted page request can also be superseded before entry, so track pending requests as part of that coordinator.

## Example 4. A confirmation dialog

The result callback sets an owned flag. A worker can consume that flag to perform the actual operation. Keep ConfirmationState alive through result delivery.

```cpp
#include <atomic>

struct ConfirmationState {
    ConfirmationState(crimson::Client& client, const char* id) : mod(client, id) {}
    crimson::Mod mod;
    std::atomic<bool> replace_requested{false};
    std::atomic<int> last_result{0};
};

void ConfirmResult(CrimsonDialogHandle, CrimsonDialogResult result, void* user) {
    auto& state = *static_cast<ConfirmationState*>(user);
    state.last_result.store(static_cast<int>(result));
    if (result == CRIMSON_DIALOG_YES) state.replace_requested.store(true);
}

CrimsonDialogHandle AskToReplace(ConfirmationState& state) {
    CrimsonDialogOptions options{};
    options.title = "Replace profile";
    options.message = "Replace the selected profile with the current settings?";
    options.yes_text = "Replace";
    options.no_text = "Keep";
    options.yes_hold_ms = 1000;
    options.on_result = ConfirmResult;
    options.user_data = &state;
    return state.mod.ShowDialog(options);
}
```

Check the returned handle. A value of zero means the request was rejected. Consume replace_requested with exchange(false) on the worker when implementing a single pending operation. Use a queue keyed by dialog handle when several independent confirmations can be active.

## Example 5. Additional control descriptors

These helpers return populated settings. The label arrays have static lifetime. Supply current_value from saved mod state before returning them in a tab.

```cpp
CrimsonModSettingItem MakeFontSetting() {
    static const char* options[] = {"Game"};
    auto item = crimson::Item(CRIMSON_CONTROL_FONT, "Font", "Overlay font", crimson::Value("Auto"));
    item.constraints.options = options;
    item.constraints.option_count = 1;
    item.constraints.max_length = 255;
    return item;
}

CrimsonModSettingItem MakeExportSetting() {
    auto item = crimson::Item(CRIMSON_CONTROL_FILE_PATH, "ExportPath", "Export destination", crimson::Value(""));
    item.constraints.file_dialog_mode = CRIMSON_FILE_SAVE;
    item.constraints.confirm_overwrite = 1;
    item.constraints.file_filter = ".json";
    item.constraints.max_length = 4094;
    return item;
}

CrimsonModSettingItem MakeExportButton() {
    auto item = crimson::Button("Export", "Export profile", "Export");
    item.constraints.confirm_message = "Export the current profile?";
    return item;
}
```

The author handles Font and ExportPath in on_setting_changed, copies their strings into owned configuration, and handles Export once in on_button_clicked. The file control selects a path; the button queues the actual write. Revalidate the destination immediately before writing.

## Example 6. Game font ownership

Use this object on one thread with a loaded host. Two variants exist. The first reads copied metadata and is the current form. The second is the 1.1.0 ownership wrapper, which keeps an AddRef IDWriteFontCollection and still works on a host that exposes copy_game_font.

Store the copied metadata in mod state and invalidate layout caches when the revision changes.

```cpp
bool RefreshFont(crimson::Client& client, CrimsonFontInfo& saved) {
    CrimsonFontInfo next{};
    if (!client.FontInfo(next)) return false;
    saved = next;
    return true;
}
```

The 1.1.0 form connects once and reports false when the client does not offer the two font operations. Refresh retains the previous font until a replacement succeeds. A successful copy owns one collection reference, released by Reset or destruction. copy_game_font and game_font_revision are retired slots: on a current host the copy clears the family and collection outputs and returns 0, so Refresh reports false and the mod keeps its last family. See [Fonts](Fonts.md) for the metadata read that replaces it.

```cpp
#include <dwrite.h>
#include <limits>
#include <string>

class GameFont {
public:
    GameFont() = default;
    GameFont(const GameFont&) = delete;
    GameFont& operator=(const GameFont&) = delete;
    ~GameFont() { Reset(); }

    bool Connect(crimson::Client& client) {
        collection_ = nullptr;
        family_.clear();
        observed_ = (std::numeric_limits<uint64_t>::max)();
        // The two font operations have no wrapper here, so inspect the negotiated table.
        const auto& api = client.Api();
        if (!CRIMSON_API_HAS(api, copy_game_font) || !CRIMSON_API_HAS(api, game_font_revision)) return false;
        client_ = &client;
        return true;
    }

    bool Refresh() {
        if (!client_) return false;
        const auto& api = client_->Api();
        const uint64_t next = api.game_font_revision();
        if (collection_ && next == observed_) return true;
        wchar_t family[256]{};
        void* copied = nullptr;
        if (!api.copy_game_font(family, 256, &copied)) return false;
        if (collection_) collection_->Release();
        collection_ = static_cast<IDWriteFontCollection*>(copied);
        family_ = family;
        observed_ = next;
        return true;
    }

    void Reset() {
        if (collection_) collection_->Release();
        collection_ = nullptr;
        family_.clear();
        observed_ = (std::numeric_limits<uint64_t>::max)();
    }

    IDWriteFontCollection* Collection() const { return collection_; }
    const wchar_t* Family() const { return family_.c_str(); }

private:
    const crimson::Client* client_ = nullptr;
    uint64_t observed_ = (std::numeric_limits<uint64_t>::max)();
    IDWriteFontCollection* collection_ = nullptr;
    std::wstring family_;
};
```

Use Collection and Family when creating a DirectWrite format, then retain that format according to its own COM lifetime. Release formats and reset GameFont before host unload. A family capacity of 256 is the example's allocation choice; an integration can use a larger buffer as needed.

## Example 7. Restrict a shortcut to selected function keys

This policy accepts F6 and F7 as the main keyboard key. Modifier combinations remain available for those main keys. Register the owner first, then apply the policy to the Shortcut item in the General tab.

```cpp
bool ConfigureShortcut(const crimson::Mod& mod) {
    const uint32_t allowed[] = {VK_F6, VK_F7};
    CrimsonBindingFilter filter{};
    filter.struct_size = sizeof(filter);
    filter.categories = CRIMSON_BIND_FUNCTION;
    filter.allow_codes = allowed;
    filter.allow_count = 2;
    return mod.SetBindingFilter("General", "Shortcut", &filter);
}
```

The host copies the allowed array during the call. Define Shortcut as CRIMSON_CONTROL_KEYBIND and persist its resulting STRING value. The mod's gameplay input handler performs the shortcut's action.

## Example 8. Update a status item

Expose an item keyed Connection in the Status tab, then replace it with the complete descriptor below when the state changes. Keep the same current state available to get_tab_content so a refresh preserves the display.

```cpp
bool UpdateConnection(const crimson::Mod& mod, bool connected) {
    auto item = crimson::Item(CRIMSON_CONTROL_STATUS_BADGE, "Connection", "Connection",
                              crimson::Value("Waiting"));
    item.read_only = 1;
    item.current_value = crimson::Value(connected ? "Ready" : "Waiting");
    item.constraints.status_tone = connected ? CRIMSON_STATUS_OK : CRIMSON_STATUS_WARNING;
    return mod.UpdateItem("Status", item);
}
```

An unloaded target can yield 0. Retain the status in owned state and use refresh for a later query when the view becomes relevant.

## Example 9. A custom row with input

The row displays an activation count and increments it on a normalized activation action. The row state is confined to render and input callbacks in this example.

```cpp
#include <cstdio>
#include <cstring>

struct CounterRow {
    explicit CounterRow(crimson::Client& client) : client(client) {}
    crimson::Client& client;
    int count = 0;
};

void DrawCounterRow(const char*, const char* item,
                    const CrimsonCustomRenderContext* ctx, void* user) {
    if (!ctx || !item || std::strcmp(item, "Counter") != 0) return;
    auto& state = *static_cast<CounterRow*>(user);
    char label[64]{};
    sprintf_s(label, "Activations: %d", state.count);
    state.client.Text(label,
        ctx->left, ctx->top, ctx->right - ctx->left,
        ctx->bottom - ctx->top, nullptr);
}

int CounterInput(const char*, const char* item,
                 const CrimsonCustomInputEvent* event, void* user) {
    if (!event || !item || std::strcmp(item, "Counter") != 0) return 0;
    if (event->kind != CRIMSON_INPUT_ACTION ||
        event->action != CRIMSON_NAV_ACTIVATE) return 0;
    auto& state = *static_cast<CounterRow*>(user);
    if (state.count < 1000000) ++state.count;
    return 1;
}

CrimsonModSettingItem MakeCounterRow() {
    // CustomRow defaults to display only; the final argument enables input.
    return crimson::CustomRow("Counter", "Counter", 80.0f, nullptr, true);
}
```

For a dedicated registration, set user_data to the CounterRow instance, on_custom_row_render to DrawCounterRow, and on_custom_row_input to CounterInput. Return MakeCounterRow in the tab content. A mod with several features can place CounterRow inside its main state and route the callbacks to that member.

## Example 10. Localized metadata

Populate the translation map before registration, then keep it immutable while registered. The callback returns English as its fallback. Apply the same lookup pattern to tabs, item titles, descriptions, and options while retaining stable keys.

```cpp
#include <unordered_map>

struct ModTranslations {
    struct Labels { std::string name; std::string description; };
    std::unordered_map<std::string, Labels> languages;
};

int LocalizedInfo(const char* language, CrimsonModInfo* out, void* user) {
    if (!out) return 0;
    const auto& translations = *static_cast<const ModTranslations*>(user);
    const auto found = translations.languages.find(language ? language : "eng");
    if (found == translations.languages.end()) {
        *out = {"Example Mod", "Settings and display."};
    } else {
        out->mod_name = found->second.name.c_str();
        out->mod_description = found->second.description.c_str();
    }
    return 1;
}
```

Register LocalizedInfo as get_mod_info and pass the ModTranslations instance through user_data, or route it through a member of your main mod state. Each successful query returns a complete pair of name and description pointers with stable lifetime.

## Example 11. A chart in a settings row

The mod owns the sample storage. Create the chart once with the series the row shows, append samples from the producer, and pass a null chart to remove it. Chart colors with zero alpha follow the theme palette, and non-finite samples are stored as gaps.

```cpp
#include <array>

struct FrametimeChart {
    FrametimeChart(crimson::Client& client, const char* id) : mod(client, id) {}
    crimson::Mod mod;
    std::array<float, 120> samples{};
    uint32_t count = 0;

    bool Create() {
        CrimsonChartSeries series{};
        series.label = "Frame time";
        series.values = samples.data();
        series.value_count = count;
        series.capacity = static_cast<uint32_t>(samples.size());
        CrimsonChart chart{};
        chart.struct_size = sizeof(chart);
        chart.kind = CRIMSON_CHART_LINE;
        chart.height_rows = 3;
        chart.value_format = "%.1f ms";
        chart.series = &series;
        chart.series_count = 1;
        return mod.SetItemChart("Performance", "Frametime", &chart);
    }

    void Push(float milliseconds) {
        // Appending a sample rebuilds nothing and may run from a worker thread.
        mod.PushChartSample("Performance", "Frametime", 0, milliseconds);
    }

    bool Remove() {
        return mod.SetItemChart("Performance", "Frametime", nullptr);
    }
};
```

Return a matching item from the tab content so the row exists before the first chart. Replace the whole chart through SetItemChart when the series labels or the scale change, and keep the value array alive while the chart is registered.

## Example 12. A hotkey listener

Listeners use the binding syntax described in [Hotkeys](Hotkeys.md). Register the owner first, then add the listener through the mod object, which supplies the identity and the connected table.

```cpp
#include <atomic>

struct ToggleHotkey {
    ToggleHotkey(crimson::Client& client, const char* id) : mod(client, id) {}
    crimson::Mod mod;
    std::atomic<bool> enabled{true};

    static void OnTriggered(const CrimsonHotkeyEvent* event, void* user) {
        auto& self = *static_cast<ToggleHotkey*>(user);
        if (!event || !self.enabled.load()) return;
        // Perform the bound action once per activation.
    }

    bool Listen() {
        const bool added = mod.ListenHotkey("toggle_feature", "Ctrl+F6", OnTriggered, this);
        return added && mod.SetHotkeyEnabled("toggle_feature", enabled.load());
    }

    bool Pause(bool paused) {
        // Pausing keeps the listener registered while the feature is unavailable.
        return mod.SetHotkeyEnabled("toggle_feature", !paused);
    }

    bool Remove() {
        // Removal synchronizes with any callback already dispatched.
        return mod.RemoveHotkeyListener("toggle_feature");
    }
};
```

ListenItemHotkey follows a keybind setting automatically when the player rebinds it, and ListenHotkeys accepts keyboard and controller alternatives in one call. A failed listener call reports that the connected host lacks hotkey support; the example then keeps the feature reachable from the settings tab. Remove the listener before the owning state is destroyed.
