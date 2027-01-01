# C++ Client and Helpers

The header-only C++ SDK provides two compatible layers inside crimson::v1 (re-exported in crimson). Settings and registration retain their existing interfaces. All existing mods written against the 1.1.0 layer (crimson::Client and crimson::Mod) continue to compile and run with zero code changes when updating the headers, because the drawing wrappers forward to the current operations. The SDK warns about deprecated drawing operations. Review the [replacement table](Overlays.md#compatibility) before rebuilding a drawing integration.

Include crimson_mod_menu.hpp to draw batched overlays. DrawList provides Rect, Ellipse, Line, Polyline, Arc, Bezier, Curve, Text and Image. Surface owns CPU pixels for [meshes, gradients and filters](Overlays.md#curves-and-textured-meshes). Check Client::Submit and keep all borrowed inputs valid until it returns.

## Downloading & installing the C++ SDK from GitHub

1. Clone the [Crimson Mod Menu GitHub repository](https://github.com/dofo7777/Crimson-Mod-Menu) or download all five core header files directly from the [include folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include):
   1. [crimson_mod_menu.hpp](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu.hpp)
   2. [crimson_mod_menu_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api.h)
   3. [crimson_mod_menu_api_query.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api_query.h)
   4. [crimson_mod_menu_enable_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_enable_api.h)
   5. [crimson_mod_menu_version.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_version.h)

The C++ SDK includes drawing batches, reusable images and effects. See [drawing layers](Overlays.md).

2. Place those files into your mod project's include folder, add that folder to your CMake or Visual Studio include path, and compile with C++17 or C++20 on Windows x64.
3. Include crimson_mod_menu.hpp in your mod files. Do not link any .lib file; the SDK resolves CrimsonModMenu.asi dynamically at runtime. A complete example mod is in the [sample_mod folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/tests/sample_mod).

## Why use the Latest C++ SDK

| Safety or convenience concern | Legacy 1.1.0 C++ SDK (Client, Mod) | Latest C++ SDK (App, Setting, ModRunner) |
| --- | --- | --- |
| Thread-safe setting storage | Mod manages std::atomic or std::mutex manually | crimson::Setting<T> uses atomics for scalars and mutex snapshots for strings & colors |
| Descriptor & string lifetimes | Mod maintains thread_local arrays and string pools | Managed automatically inside App query callbacks |
| Unload & callback races | Mod implements its own barrier and worker join | App::TryStop() drains in-flight callbacks and reports whether unload is safe, so a loader unloads only after a successful stop; ModRunner retains a module reference |
| DllMain loader lock | Mod spawns threads and tracks cancellation manually | ModRunner::Attach & ModRunner::Detach handle Win32 thread creation, cancellation, and FreeLibraryAndExitThread |
| C++ exceptions at C ABI boundary | Mod wraps each callback manually | App catches all exceptions inside every callback and records diagnostics via HasCallbackError() |
| Persistence & discard snapshots | Mod restores values via GetStoredValue and handles SetDiscardCallback | EnablePersistence() restores all settings on Start() and restores saved snapshots automatically on discard |
| Out-of-range & NaN values | Mod validates incoming values manually | Clamped or rejected automatically before updating bound state |
| COM & handle ownership | Mod calls Release, file_close, ini_release, RemoveHook manually | OwnedFont, ManagedFile, IniDocument, and ScopedHook provide move-only RAII cleanup |

## Latest C++ SDK reference (App, Setting, ModRunner, RAII)

### crimson::ModRunner and crimson::Setting<T>

ModRunner bootstraps your initialization worker outside the Windows DllMain loader lock and holds a module reference until the worker exits. Setting<T> binds directly to App controls and supports concurrent reads and writes from any game thread.

| Type | Purpose | Key operations |
| --- | --- | --- |
| crimson::ModRunner | Loader-lock-safe DllMain launcher | Attach(module, worker), Detach(reserved), StopFlag(), IsStopping() |
| crimson::Setting<T> | Thread-safe setting variable (bool, int, float, std::string, CrimsonColorRGBA) | Get(), Set(value), implicit conversion to T, assignment = |
| crimson::OwnedConfigEntry | Deep copy of CrimsonModConfigEntry for worker queues | OwnedConfigEntry::FromC(entry) |
| CrimsonFontInfo | Copied family and revision | Client::FontInfo(info) |
| crimson::OwnedFont | RAII game font collection (deprecated; needs a host that still exposes copy_game_font) | Refresh(client), Reset(), Family(), RawCollection(), Revision() |
| crimson::ManagedFile | RAII host-managed streaming file | Read, Write, Seek, Size, Flush, Close |
| crimson::IniDocument | RAII host-managed INI parser & editor | Get, Set, Append, CopyText, Reset |
| crimson::ScopedHook | RAII managed hook handle | Enable(), Disable(), SetPriority(), Release(), Reset() |
| crimson::GuardQuery, crimson::GuardEvent | Exception isolation for raw C callbacks | GuardQuery(failed_flag, fn), GuardEvent(failed_flag, fn) |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Use Setting<T> for lock-free gameplay reads and ModRunner for loader-lock-safe startup.
crimson::Setting<bool> g_active{true};
crimson::Setting<float> g_multiplier{1.5f};
crimson::ModRunner g_runner;

void GameplayHookTick() {
    if (!g_active.Get()) return;
    const float scale = g_multiplier.Get();
    (void)scale;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// With Legacy 1.1.0 C++ SDK, maintain atomic or mutex-protected state manually.
static std::atomic<bool> g_activeLegacy{true};
static std::atomic<float> g_multiplierLegacy{1.5f};

void GameplayHookTickLegacy() {
    if (!g_activeLegacy.load(std::memory_order_acquire)) return;
    const float scale = g_multiplierLegacy.load(std::memory_order_acquire);
    (void)scale;
}
```

#### C API

```c
// In C, synchronize shared settings explicitly with SRWLOCK or interlocked operations.
static volatile long g_activeC = 1;

void GameplayHookTickC(void) {
    if (!InterlockedCompareExchange(&g_activeC, 1, 1)) return;
}
```

<!-- sdk-tabs:end -->

### crimson::App lifecycle and configuration

| Method | Parameters and purpose |
| --- | --- |
| App(mod_id, fallback_name, version, author) | Construct mod controller owning Client and Mod |
| Description(text) | Set default mod description |
| LocalizedInfo(lang, name, desc) | Register localized mod name and description |
| Homepage(url, title, summary) | Configure optional homepage tab and external URL |
| LocalizedHomepage(lang, title, summary) | Register localized homepage title and summary |
| EnableLogging(max_files, min_level, flags) | Configure rotated host-format logging on Start() |
| EnablePersistence(flags) | Enable host INI saving and restore all saved values on Start() |
| OnSave(cb) | Invoked after settings save; OnSaveEntries(cb) receives std::vector<OwnedConfigEntry> |
| OnReset(cb) | Invoked after defaults are restored for a tab or all tabs |
| OnEnabledChanged(cb, flags) | Listen for player enable switch changes |
| Tab(key, title) | Declare or reuse a tab and return a TabBuilder |
| Start(host) | Connect, configure logging, restore persistence, register mod, and apply item options |
| WaitAndStart(timeout, cancel) | Wait outside DllMain for host load and start |
| RequireAndStart(timeout, cancel) | Wait, show localized missing-host dialog if needed, and start |
| Stop() | Signal stopping, unregister (cleaning hooks, hotkeys, logs), and drain in-flight callbacks |
| HasCallbackError(), LastCallbackError(), ClearCallbackError() | Inspect exceptions contained at callback boundaries |

### TabBuilder, SectionBuilder, and ItemBuilder

TabBuilder provides Localized(lang, title), Managed(bool), Action(key, label, vk, gamepad_btn, on_click, enabled), and Section(key, title).

SectionBuilder provides Localized(lang, title) and declarative constructors for all 25 control types:

| Builder method | Control type | Supported value bindings |
| --- | --- | --- |
| Toggle(key, title, binding_or_default) | CRIMSON_CONTROL_TOGGLE | bool, bool&, std::atomic<bool>&, Setting<bool>& |
| Slider(key, title, binding_or_default, min, max, step, fmt) | CRIMSON_CONTROL_SLIDER (float) | float, float&, std::atomic<float>&, Setting<float>& |
| IntSlider(key, title, binding_or_default, min, max, step, fmt) | CRIMSON_CONTROL_SLIDER (int) | int, int&, std::atomic<int>&, Setting<int>& |
| Number, IntNumber | CRIMSON_CONTROL_NUMBER | float or int, raw ref, Setting<T>& |
| Dropdown(key, title, binding_or_default, options) | CRIMSON_CONTROL_DROPDOWN | int, int&, std::atomic<int>&, Setting<int>& |
| EnumButton(key, title, binding_or_default, options, btn, on_click) | CRIMSON_CONTROL_ENUM_BUTTON | int, int&, Setting<int>& |
| Button(key, title, btn_text, on_click) | CRIMSON_CONTROL_BUTTON | Action callback |
| Text, MultilineText | CRIMSON_CONTROL_TEXT, CRIMSON_CONTROL_MULTILINE_TEXT | std::string, std::string&, Setting<std::string>& |
| Date, Time | CRIMSON_CONTROL_DATE, CRIMSON_CONTROL_TIME | std::string, std::string&, Setting<std::string>& |
| Keybind, GamepadBind | CRIMSON_CONTROL_KEYBIND, CRIMSON_CONTROL_GAMEPAD_BIND | std::string, std::string&, Setting<std::string>& |
| Color, ColorRgb | CRIMSON_CONTROL_COLOR, CRIMSON_CONTROL_COLOR_RGB | CrimsonColorRGBA, ref, Setting<CrimsonColorRGBA>& |
| MultiSelect(key, title, binding_or_default, options) | CRIMSON_CONTROL_MULTI_SELECT | int, int&, std::atomic<int>&, Setting<int>& |
| RangeSlider(key, title, binding_or_default, min, max, step, is_int, fmt) | CRIMSON_CONTROL_RANGE_SLIDER | std::string, std::string&, Setting<std::string>&, or (low, high) |
| ProgressBar(key, title, binding_or_default, min, max, overlay, tone) | CRIMSON_CONTROL_PROGRESS_BAR | float, Setting<float>& |
| StatusBadge(key, title, value, tone) | CRIMSON_CONTROL_STATUS_BADGE | Static or live-updated via UpdateStatusBadge |
| Table(key, title, headers, rows) | CRIMSON_CONTROL_TABLE | Updated via UpdateTable and SetTableCellStyles |
| FilePath, OpenFile, SelectFolder, SaveFile | CRIMSON_CONTROL_FILE_PATH | std::string, std::string&, Setting<std::string>& |
| Font(key, title, binding_or_default, include_game_font) | CRIMSON_CONTROL_FONT | std::string, std::string&, Setting<std::string>& |
| ReorderItem(key, title, binding_or_default, index, total) | CRIMSON_CONTROL_REORDER_ITEM | bool, bool&, Setting<bool>& |
| CustomRow(key, title, height, focusable) | CRIMSON_CONTROL_CUSTOM_ROW | OnEnter, OnExit, OnRender, OnInput |
| LongText, EmptyRow, Item(raw_item) | LONG_TEXT, EMPTY_ROW, or custom descriptor | Read-only text, activation row, or raw C struct |

ItemBuilder chains .Description(), .Localized(lang, title, desc), [.LocalizedOptions(lang, labels)](Localization.md), .Tooltip(), .LocalizedTooltip(lang, text), .RequiresRestart(), .ReadOnly(), .Placeholder(), .Confirm(msg, title, yes, no), .Tone(), .OverlayText(), .Radial(flags), .RadialToggle(...), .RadialMultiState(...), .Presentation(flags), .BindingFilter(...), .Icon(...), .CellStyles(...), .Chart(...), .OnChange(...), .OnBoolChange(...), .OnIntChange(...), .OnFloatChange(...), .OnStringChange(...), .OnColorChange(...), .OnClick(...), .Hotkey(id, cb), .OnEnter(...), .OnExit(...), .OnRender(...), and .OnInput(...).

### Runtime App operations

| Category | Methods |
| --- | --- |
| Values and UI updates | GetBool, GetInt, GetFloat, GetString, GetColor, SetBool, SetInt, SetFloat, SetString, SetColor, Refresh, SetSectionVisible, ScrollTab, GetTabScroll, GetVisibleItems, UpdateProgressBar, UpdateStatusBadge, UpdateTable, SetTableCellStyles, PushChartSample, UpdateRadialToggle, UpdateRadialMultiState |
| Dialogs and Toasts | Toast, CancelToast, UpdateToast, DismissToast, ShowDialog, ShowInputDialog, ShowKnowledgePopup, CloseDialog |
| Pages and overlays | OpenPage, ClosePage, SetTabCustomPage, ClearTabCustomPage, SetModCustomPage, ClearModCustomPage, DrawControl, FocusControl, GetThemePalette, DrawKeyguide, DrawScrollbar, DrawTabBar, DrawSectionHeader, DrawPanelSheet, SetOverlay, SetOverlayEnabled, RemoveOverlay |
| Hotkeys and hooks | OnHotkey, OnItemHotkey, ScanAndHook, InstallHook, InstallExportHook |
| Managed files and logs | DataDir, FileExists, ReadModFile, WriteModFile, RemoveModFile, LogTrace, LogDebug, LogInfo, LogWarn, LogError |

### Lightweight host session & UTF-8 output helpers

Mods that register a raw CrimsonModRegistration descriptor directly on top of CrimsonModMenuApiV1 without constructing crimson::App, crimson::Client, or crimson::Mod can use crimson::v1::ModHostSession to wrap LoadApi, register_mod, and unregister_mod. Standard App::Start and Client::Connect calls also leave the mod running normally when CrimsonModMenu.asi is absent; only RequireHost and RequireAndStart prompt the user when the host is missing. Callback implementations that write into caller-supplied character buffers can use crimson::v1::CopyUtf8Output to guarantee null termination.

| Helper | Purpose | Return value & behavior |
| --- | --- | --- |
| crimson::v1::ModHostSession::Register(reg) | Detect CrimsonModMenu.asi, negotiate CrimsonModMenuApiV1, and call register_mod | Returns true when already registered or when registration succeeds; returns false when the host is absent, API negotiation fails, or register_mod returns 0 |
| crimson::v1::ModHostSession::Unregister(process_exiting) | Unregister on unload when safe | Calls unregister_mod only when process_exiting is false, the host module handle still matches, and unregister_mod is present, then clears session state |
| crimson::v1::ModHostSession::IsRegistered(), Host(), Api() | Inspect session state | Reports whether registration is active, the host HMODULE, and the negotiated CrimsonModMenuApiV1 reference |
| crimson::v1::CopyUtf8Output(src, out_buf, out_buf_size) | Copy std::string_view or const char* into an output buffer | Returns 0 when out_buf is null or out_buf_size is 0; otherwise copies at most out_buf_size - 1 bytes, writes a trailing null byte, and returns 1 |

Keep three safety rules in mind when using these helpers. First, keep reg.mod_id in static or mod-owned stable storage for the entire session, because ModHostSession retains the pointer rather than copying the string. Second, call Register outside DllMain so the Windows loader lock cannot block host initialization, and pass process_exiting as true during process shutdown so Unregister skips remote calls into a tearing-down module. Third, CopyUtf8Output truncates at byte boundaries when a string exceeds out_buf_size - 1 bytes, so size output buffers generously when returning multi-byte UTF-8 text.

All three SDK forms below share the same CrimsonModMenuApiV1 function table, API v1, and registration ABI v1.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
#include "crimson_mod_menu.hpp"

namespace {
crimson::v1::ModHostSession g_session;
const char* const kModId = "example_optional_mod";
}

bool TryRegisterOptionalHost(CrimsonModRegistration& reg) {
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = kModId;
    reg.fallback_name = "Example Optional Mod";
    return g_session.Register(reg);
}

int WriteStatusText(std::string_view text, char* out_buf, size_t out_buf_size) {
    return crimson::v1::CopyUtf8Output(text, out_buf, out_buf_size);
}

void ShutdownOptionalHost(bool process_exiting) {
    g_session.Unregister(process_exiting);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
#include "crimson_mod_menu.hpp"

static crimson::Client g_client;
static crimson::Mod g_mod(g_client, "example_optional_mod");
static bool g_registered = false;

bool TryRegisterOptionalHostLegacy(const CrimsonModRegistration& reg) {
    if (g_registered) return true;
    if (!crimson::IsHostLoaded() || !g_client.Connect()) return false;
    g_registered = g_mod.Register(reg);
    return g_registered;
}

int WriteStatusTextLegacy(const char* text, char* out_buf, size_t out_buf_size) {
    if (!out_buf || out_buf_size == 0) return 0;
    const size_t len = text ? std::strlen(text) : 0;
    const size_t n = (len < out_buf_size - 1) ? len : (out_buf_size - 1);
    if (n > 0) std::memcpy(out_buf, text, n);
    out_buf[n] = '\0';
    return 1;
}

void ShutdownOptionalHostLegacy(bool process_exiting) {
    if (!g_registered) return;
    if (!process_exiting && crimson::IsHostLoaded()) g_mod.Unregister();
    g_registered = false;
}
```

#### C API

```c
#include "crimson_mod_menu_api.h"
#include "crimson_mod_menu_api_query.h"
#include <string.h>

static HMODULE g_host = NULL;
static CrimsonModMenuApiV1 g_api;
static int g_registered = 0;

int TryRegisterOptionalHostC(const CrimsonModRegistration* reg) {
    if (g_registered) return 1;
    if (!reg) return 0;
    HMODULE host = GetModuleHandleW(L"CrimsonModMenu.asi");
    if (!host) return 0;
    CrimsonModMenuGetApiFn get_api =
        (CrimsonModMenuGetApiFn)GetProcAddress(host, "CrimsonModMenu_GetApi");
    CrimsonModMenuApiV1 api;
    memset(&api, 0, sizeof(api));
    if (!get_api || !get_api(CRIMSON_MOD_MENU_API_VERSION_1, &api, sizeof(api))) return 0;
    if (!api.register_mod || api.register_mod(reg) != 1) return 0;
    g_host = host;
    g_api = api;
    g_registered = 1;
    return 1;
}

int WriteStatusTextC(const char* text, char* out_buf, size_t out_buf_size) {
    if (!out_buf || out_buf_size == 0) return 0;
    size_t len = text ? strlen(text) : 0;
    size_t n = (len < out_buf_size - 1) ? len : (out_buf_size - 1);
    if (n > 0) memcpy(out_buf, text, n);
    out_buf[n] = '\0';
    return 1;
}

void ShutdownOptionalHostC(int process_exiting) {
    if (!g_registered) return;
    if (!process_exiting && g_host &&
        GetModuleHandleW(L"CrimsonModMenu.asi") == g_host &&
        CRIMSON_API_HAS(g_api, unregister_mod)) {
        g_api.unregister_mod("example_optional_mod");
    }
    g_registered = 0;
    g_host = NULL;
    memset(&g_api, 0, sizeof(g_api));
}
```

<!-- sdk-tabs:end -->

## Legacy 1.1.0 C++ SDK (Client, Mod, TextEditor)

Mods written against crimson::Client and crimson::Mod continue to work without modification. LoadApi validates every advertised member of a version 1 table, and Client negotiates once and shares the table across Mod and TextEditor.

| Client operation | Purpose |
| --- | --- |
| Connect(host), WaitAndConnect(timeout), RequireAndConnect(name, timeout) | Negotiate the API with the chosen or default host |
| Api() | Access the negotiated CrimsonModMenuApiV1 |
| HasEnableSwitch(), HasHotkeys(), HasAudio(), IsAudioAvailable() | Query optional capabilities on the connected table |
| PlayUiSound(sound, volume) | Request a catalogue sound by enum or event name, with volume defaulting to 1.0f |
| RefreshMods(), IsMenuOpen() | Refresh mod metadata or query menu visibility |
| Text(text, x, y, width, height, params) | Draw UTF-8 or wide text according to the overload |
| ActiveLanguage(), OverlayState(mod_id, layer_id), FontInfo(info) | Query active language, overlay state, and font revision |
| DrawOverlayText(target, text, x, y, width, height, params) | Deprecated 1.1.0 spelling. The target is ignored and the call forwards to Text |
| GetOverlayBackend() | Reports Present for UI Hook or unknown when inactive. Older hosts can also report DirectComposition |
| Submit(commands, count), Submit(batch), SetLayer(mod, id, layer), RemoveLayer(mod, id) | Submit draw commands and manage drawing layers |
| IsMemoryReadable, IsMemoryExecutable, QueryMemory, ReadMemory | Inspect and read process memory safely |
| IsKeyDown, ReadGamepad, PrepareHookMemory | Read physical input and reserve nearby hook trampoline memory |
| ScanModuleInfo, ScanPattern, ScanUniqueCode, ScanResolve, ScanRttiVtable | Scan modules, resolve RIP-relative targets, and look up RTTI vtables |
| GetHookInfo, ListTargetHooks, ListModHooks, InspectTargetDetour, GetHookDiagnostics | Inspect managed hooks and multi-mod chains |

Use PlayUiSound and Client::Text. The SDK warns on deprecated drawing calls. Client::Submit accepts a command array and count. Client::SetLayer and Client::RemoveLayer manage [drawing layers](Overlays.md).

PlaySound, PlaySoundA, PlaySoundW, DrawText, DrawTextA, DrawTextW, DrawOverlayText and GameFontRevision remain available as compatibility aliases that forward to PlayUiSound, Text and FontInfo. Prefer the current names in new integrations to avoid Windows macro name collisions and deprecation warnings.

### Waiting for the host and detecting an installation

| Operation | Result and default |
| --- | --- |
| IsHostLoaded() | True while CrimsonModMenu.asi is loaded in the process; no file access |
| IsInstalled() | True when loaded, or when CrimsonModMenu.asi exists beside the game executable |
| WaitForHost(timeout, cancel) | Polls for the host and returns true on load; 15 seconds by default, cancellable via std::atomic<bool> |
| RequireHost(mod_name, timeout, cancel) | Waits, shows a localized prompt if missing or unloaded, and returns false so the caller stops loading |
| kHostWaitDefault, kHostWaitPoll | 15 seconds total budget and 50 milliseconds between polls |

Call these operations outside DllMain. Inside DllMain, holding the Windows loader lock prevents CrimsonModMenu.asi from finishing initialization.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
#include "crimson_mod_menu.hpp"

crimson::App g_app("example_mod", "Crimson Example Mod");
crimson::ModRunner g_runner;

void ModEntry(const std::atomic<bool>& stop_requested) {
    g_app.EnablePersistence().EnableLogging();
    g_app.Tab("Main", "Main").Section("Core", "Core").Toggle("On", "Enable", true);
    if (!g_app.RequireAndStart(crimson::v1::kHostWaitDefault, &stop_requested)) return;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
#include "crimson_mod_menu.hpp"

bool StartLegacyMod(crimson::Client& client, crimson::Mod& mod) {
    if (!crimson::RequireHost("Crimson Example Mod")) return false;
    if (!client.Connect()) return false;
    mod.ConfigureLog(5, CRIMSON_LOG_INFO);
    mod.EnableHostPersistence();
    CrimsonModRegistration reg{};
    reg.fallback_name = "Crimson Example Mod";
    return mod.Register(reg);
}
```

#### C API

```c
#include "crimson_mod_menu_api.h"
#include "crimson_mod_menu_api_query.h"

int StartCMod(CrimsonModMenuApiV1* out_api) {
    HMODULE host = GetModuleHandleW(L"CrimsonModMenu.asi");
    if (!host) return 0;
    CrimsonModMenuGetApiFn get_api = (CrimsonModMenuGetApiFn)GetProcAddress(host, "CrimsonModMenu_GetApi");
    if (!get_api || !get_api(CRIMSON_MOD_MENU_API_VERSION_1, out_api, sizeof(*out_api))) return 0;
    CrimsonModRegistration reg = {0};
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "example_mod";
    reg.fallback_name = "Crimson Example Mod";
    return out_api->register_mod(&reg);
}
```

<!-- sdk-tabs:end -->

### crimson::Mod methods

| Operation | Parameters | Purpose |
| --- | --- | --- |
| Register, Unregister | registration or none | Set ABI, structure size, and identity, then register or remove explicitly |
| Refresh, SetTabContent, UpdateItem, SetSectionVisible | tab, scope, content, item, visible | Refresh or replace loaded tab state and visibility |
| ScrollTab, GetTabScroll, GetVisibleItems | tab, mode, offset, state, items | Programmatic scroll control and visible row layout queries |
| SetBindingFilter, SetItemCallbacks, SetTabActions, SetTabManaged | tab, item, filter, callbacks, actions, managed | Configure binding restrictions, per-item handlers, bar actions, and managed saving |
| SetItemPresentation, SetItemIcon, SetItemTooltip | tab, item, flags, icon, text | Configure action row layout, leading RGBA8 icons, and hover tooltips |
| SetItemRadial, SetItemRadialOptions, SetItemRadialToggle, SetItemRadialMultiState, SetItemRadialState | tab, item, options, state | Configure quick wheel visibility, toggle or multi-state presentation, and live state |
| SetTableCellStyles, SetItemChart, PushChartSample | tab, item, styles, chart, series, value | Color table cells and attach or stream chart controls |
| IsEnabled, SetEnabledListener, SetDiscardCallback | callback, user, flags | Query enable state and listen for enable or discard events |
| ListenHotkey, ListenHotkeys, ListenItemHotkey, SetHotkeyListener, SetHotkeyEnabled, RemoveHotkeyListener | id, binding, tab, item, callback, enabled | Manage keyboard and gamepad hotkey listeners |
| SetOverlay, OpenPage, ClosePage, SetTabCustomPage, SetModCustomPage, DrawControl, FocusControl, GetThemePalette, DrawKeyguide, DrawScrollbar, DrawTabBar, DrawSectionHeader, DrawPanelSheet | layer, config, page, callbacks, options, bounds | Manage overlay layers, custom tabs, mod entry pages, embedded controls, keyguides, scrollbars, tab bars, and sheets |
| ShowDialog, ShowInputDialog, ShowMultilineInputDialog, ShowKnowledgePopup, CloseDialog | options, popup, dialog | Display native dialogs, text input prompts, and knowledge popups |
| ShowToast, ShowToast(msg, title, ...), CancelToast, UpdateToast, DismissToast | toast or message strings, handle | Submit, update, dismiss, or cancel Toast notifications |
| EnableHostPersistence, GetStoredValue, GetStoredBool, GetStoredInt, GetStoredFloat, GetStoredString, GetStoredColor | flags, tab, item, fallback | Enable host saving and read stored startup values |
| ConfigureLog, Log, LogTrace, LogDebug, LogInfo, LogWarn, LogError, FlushLog, GetLogPath | max_files, min_level, message, category | Write rotated logs in host format |
| InstallHook, InstallHookT, InstallHooks, InstallExportHook, InstallExportHookT, InstallRttiVtableHook, ScanAndInstallHook, ScanAndInstallHookT, EnableHook, DisableHook, SetHooksEnabled, SetHookPriority, RemoveHook, RemoveAllHooks | request, handle, priority, enabled | Install and manage multi-mod safe hooks |
| DataDir, FilePath, FileExists, ReadModFile, WriteModFile, RemoveModFile, CopyModFile, ImportLegacyFile | relative, data, source, target | Manage mod-owned files inside CrimsonModMenu\<mod_id> |

### crimson::TextEditor

Construct TextEditor with Client, initial text, max_bytes, and multiline. Defaults are empty text, 4096 bytes, and single-line editing. The object owns its handle, supports moves, and releases the handle on destruction. Construct, draw, and destroy editors on the render callback thread while the host remains loaded. See [Text and Editors](Text.md).

### Pure descriptor builders and binding helpers

All descriptor builders belong to crimson: Value, Item, RequiresRestart, Toggle, Slider, IntSlider, Number, Dropdown, EnumButton, Button, Text, MultilineText, Date, Time, Keybind, GamepadBind, Color, ColorRgb, LongText, CustomRow, EmptyRow, and ReorderItem. Binding and range helpers include Binding, ParseBinding, SerializeBinding, PadButtons, Matches, FormatRangeValue, and ParseRangeValue.
