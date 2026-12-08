# C++ Client and Helpers

The C++ API offers Client, Mod, and TextEditor in crimson::v1. The names crimson::Client, crimson::Mod, crimson::TextEditor, and crimson::LoadApi select the same v1 interface.

## Connection

LoadApi takes a CrimsonModMenuApiV1 reference and an optional host module handle. It returns true after validating every advertised member of a version 1 table. A failed attempt clears its output and supports a later retry.

Client::Connect accepts an optional HMODULE. It negotiates once for all features. A connected Client exposes its table through Api and converts to true; an older host can leave later capabilities unavailable. Keep the Client alive longer than Mod objects that reference it. Passing an explicit HMODULE selects that host for all Mod methods, including enable queries and listeners. Enable helpers use the negotiated table without another module lookup. Shorter hosts lacking these members report HasEnableSwitch false, IsEnabled true and SetEnabledListener false.

| Client operation | Purpose |
| --- | --- |
| Connect(host) | Negotiate the API with the chosen or default host |
| Api() | Access the negotiated CrimsonModMenuApiV1 |
| HasEnableSwitch() | Check enable queries and listeners on the connected table |
| HasHotkeys() | Check hotkey capabilities in the main table |
| HasAudio() | Check audio capabilities in the main table |
| IsAudioAvailable() | Check current audio output readiness |
| PlayUiSound(sound, volume) | Request a catalogue sound by enum or event name, with volume defaulting to 1.0f |
| RefreshMods() | Refresh the mod list metadata |
| IsMenuOpen() | Query menu visibility |
| DrawOverlayText(target, text, x, y, width, height, params) | Draw UTF 8 or wide text according to the overload |

PlaySound and DrawText remain available as compatibility aliases. Prefer PlayUiSound and DrawOverlayText in new integrations to avoid Windows macro name collisions.

## Waiting for the host and detecting an installation

Two questions look alike and must stay separate. Installation asks whether CrimsonModMenu.asi exists beside the game executable. Loading asks whether the host module is present in the process right now. A mod can be installed and not loaded, and the module handle alone cannot tell that state apart from a missing installation.

| Operation | Result and default |
| --- | --- |
| IsHostLoaded | True while the host module is present in the process; no file access |
| IsInstalled | True when the module is loaded, or when CrimsonModMenu.asi exists beside the game executable |
| WaitForHost | Polls for the host and returns true on load; 15 seconds by default, or the budget you pass |
| RequireHost | Waits, then shows the prompt that matches the installation state, and returns false so the caller stops loading |
| kHostWaitDefault | 15 seconds, the budget used by WaitForHost and RequireHost |
| kHostWaitPoll | 50 milliseconds between polls |

Fifteen seconds is chosen from measured loading, not from a guess. Enumerating 2000 ASI files takes about 30 milliseconds, so listing is never the bottleneck. Loading them takes 5.5 seconds once the files are cached, about 2.75 milliseconds each, and 194 seconds on first touch, about 97 milliseconds each, because every new file is inspected before it maps. A game also needs at least a minute to reach a usable state, so a mod that gives up after 15 seconds is early rather than late: by then the host either loaded or the installation is wrong. Pass a larger budget when your deployment is unusually heavy.

Call these operations outside the module load callback. Inside DllMain the loader lock is held, so the host cannot finish loading while you sleep and the wait simply ends in the timeout. Start a worker thread after loading completes, or wait from the first callback the host invokes.

RequireHost is optional. Mods that require Crimson Mod Menu can call RequireHost to display the built-in prompt and stop loading, while mods with optional menu support or custom error handling can call WaitForHost or Client::Connect directly instead.

RequireHost covers both failure states. Without an installation it asks the player to install Crimson Mod Menu. With an installation that never loaded it asks the player to check the ASI loader. Both prompts use the system interface language, cover English, Simplified Chinese, Traditional Chinese, Korean, Japanese, German, French, Spanish for Spain, Spanish for Mexico, Portuguese for Brazil, Russian, Italian, Polish, Turkish, and Arabic, and append the English copy on non English systems. Neither prompt reads a configuration file, and Yes opens the Nexus Mods page.

```cpp
#include <chrono>
#include "crimson_mod_menu.hpp"

bool StartMod()
{
    if (!crimson::RequireHost("Crimson Example Mod")) return false;
    crimson::Client client;
    if (!client.Connect()) return false;
    return RegisterControls(client);
}

bool StartModWithLongerWait()
{
    if (!crimson::WaitForHost(std::chrono::milliseconds(30000)))
    {
        const bool installed = crimson::IsInstalled();
        LogStartupProblem(installed ? "installed but not loaded" : "not installed");
        return false;
    }
    return true;
}
```

The example assumes the SDK declarations are in scope. Keep the calling thread free while waiting, and never retry in a loop that blocks rendering.

## Mod

[Audio](Audio.md) documents native sounds and their playback lifetime. Access all operations through Client::Api or the convenience methods; audio uses the same connection as settings.

Construct Mod with a Client reference and a stable identity string. Each method supplies that identity automatically.

| Operation | Parameters | Purpose |
| --- | --- | --- |
| Register | registration, optional | Set the ABI, structure size, and identity, then register |
| Unregister | None | Remove the registration explicitly |
| Refresh | tab, scope | Refresh the mod or a chosen tab |
| SetTabContent | tab, content | Replace or invalidate tab content |
| UpdateItem | tab, item, optional target_key | Replace a loaded item |
| SetSectionVisible | tab, section, visible | Change loaded section visibility |
| SetBindingFilter | tab, item, filter | Set or clear a binding policy |
| SetItemCallbacks | item, callbacks | Replace independent item handlers |
| SetTabActions | tab, actions, count | Replace the tab's page actions |
| IsEnabled | None | Query this mod through the connected table; unavailable capability defaults to enabled |
| SetEnabledListener | callback, user, optional flags | Listen for enable changes using the same host connection |
| SetDiscardCallback | callback, optional user | Restore owned saved state when the native Discard action runs; null removes the callback |
| SetTabManaged | tab, managed | Choose mod owned saving for a tab |
| SetItemPresentation | tab, item, flags | Configure a row's presentation |
| SetItemIcon | tab, item, icon | Set or clear an ordinary row icon |
| SetTableCellStyles | tab, item, styles, count | Replace table cell text colors |
| SetItemChart | tab, item, chart | Set, replace or remove a chart |
| PushChartSample | tab, item, series, value | Append a chart sample |
| ListenHotkey | id, binding, callback, optional user | Watch one binding |
| ListenHotkeys | id, bindings, count, callback, optional user | Watch keyboard and controller alternatives |
| ListenItemHotkey | id, tab, item, callback, optional user | Follow a binding setting automatically |
| SetHotkeyListener | id, descriptor | Replace the complete listener configuration |
| SetHotkeyEnabled | id, enabled | Pause or resume a listener |
| RemoveHotkeyListener | id | Remove a listener and synchronize with its callback |
| SetOverlay | layer, config | Create, update, or remove an overlay |
| OpenPage | page, callbacks, optional user | Open a custom page |
| OpenPage | page, options | Open a custom page with CrimsonCustomPageOptions, including a transparent background |
| ClosePage | None | Close this mod's page |
| GetVisibleItems | items, capacity, total | Query visible settings |
| ShowDialog | options | Return a dialog handle |
| ShowInputDialog | options | Open a single line input dialog with an owned initial value |
| ShowMultilineInputDialog | options | Open a multiline input dialog with an owned initial value |
| ShowKnowledgePopup | popup | Return a handle for a knowledge panel popup |
| CloseDialog | dialog | Cancel an owned dialog |
| ShowToast | toast | Submit a notification and return its handle |
| CancelToast | handle | Remove an owned Toast immediately |
| UpdateToast | handle, toast | Replace a queued or visible Toast and restart its display timing |
| DismissToast | handle | Remove a queued Toast or start the visible Toast's exit |
| EnableHostPersistence | flags, default 0 | Enable saving by the host |
| GetStoredValue | tab, item, value, text | Copy a stored value into caller owned state |

Register and Unregister are explicit lifetime operations. Arrange Unregister before mod state is destroyed. Refresh with a populated tab and the default scope selects CRIMSON_REFRESH_TAB automatically.

[Hotkey listeners](Hotkeys.md) documents binding syntax, event data, threading and usage examples. Its operations use the same main table.

## TextEditor

Construct TextEditor with Client, initial text, max_bytes, and multiline. Defaults are empty text, 4096 bytes, and single line editing. The object owns its handle, supports moves, and releases the handle when destroyed.

Draw returns editor result flags. GetText returns an owned std::string. SetText replaces the content. Focus requests focus. DefaultStyle takes a Client and returns a populated CrimsonTextEditorStyle.

Construct, use, move with care, and destroy editors on the render callback thread while the host remains loaded. [Text](Text.md) describes the underlying semantics.

## Setting helpers

All helpers below belong to crimson. They produce API values or descriptors; the mod retains the storage referenced by descriptor pointers.

| Helper | Purpose and important defaults |
| --- | --- |
| Value | Create STRING, INT, FLOAT, BOOL, or COLOR from the corresponding argument |
| Item | Create a descriptor from kind, key, title, and optional value |
| RequiresRestart(item, required = true) | Return a descriptor with the restart notice property set; see [Settings](Settings.md#settings-that-require-a-restart) |
| Toggle | Boolean setting |
| Slider | Floating slider, default step 0.05 and format %.2f |
| IntSlider | Integer slider, default step 1 and format %d |
| Number | Numeric editor with range, step, is_int, and optional format |
| Dropdown | Option selection from a fixed array of labels |
| EnumButton | Option selection with an action label, default Apply |
| Button | Action row, default label Run |
| Text | Single line setting, default capacity 64 |
| MultilineText | Multiline setting, default capacity 512 |
| Date | Date string, default 2026-01-01 |
| Time | Time string, default 12:00:00 |
| Keybind | Keyboard assignment, default empty |
| GamepadBind | Controller assignment, default empty |
| Color | RGBA setting |
| ColorRgb | RGB setting with opaque alpha |
| LongText | Descriptive row |
| CustomRow | Custom content, default height 64 and display-only; pass true as the final focusable argument for input |
| EmptyRow | Activation or spacing row |
| ReorderItem | Enabled value plus order index and total |

Use Item followed by explicit constraints for additional controls such as tables, file paths, fonts, and ranges. Helpers initialize default_value and current_value from the supplied initial value; update current_value when the saved state differs.

## Binding and range helpers

| Helper | Purpose |
| --- | --- |
| Binding | Stores gamepad, code, and modifiers |
| ParseBinding | Parse text into Binding, with a gamepad selector |
| SerializeBinding | Produce a readable binding string |
| PadButtons | Convert XINPUT_GAMEPAD input into the supported button and trigger mask |
| Matches | Compare a parsed binding with current modifiers, key state, and controller buttons |
| FormatRangeValue | Produce the low,high range string |
| ParseRangeValue | Read the two endpoints from a range string |

Keep strings returned by formatting or serialization alive while a descriptor points to their contents. [Safety](Safety.md) gives examples of ownership and thread mistakes to avoid.

## Managed logging, scanner, and hook wrappers

The C++ Client and Mod classes expose checked wrappers (using CRIMSON_API_HAS internally) for host-managed runtime services:

| Owner | Methods | Purpose |
| --- | --- | --- |
| Mod | ConfigureLog, Log, LogTrace, LogDebug, LogInfo, LogWarn, LogError, FlushLog, GetLogPath | Write rotated mod logs in host format; see [Managed logging](Logging.md) |
| Client | ScanModuleInfo, ScanPattern, ScanUniqueCode, ScanResolve, ScanRttiVtable | Scan loaded modules, resolve RIP-relative or .pdata bounds, and query RTTI vtables |
| Mod | InstallHook, InstallHooks, InstallExportHook, InstallRttiVtableHook, ScanAndInstallHook | Install multi-mod safe inline, export, virtual table, or scan-driven hooks |
| Mod | EnableHook, DisableHook, SetHooksEnabled, SetHookPriority, RemoveHook, RemoveAllHooks | Control hook state, chain priority, and cleanup |
| Client | GetHookInfo, ListTargetHooks, ListModHooks, InspectTargetDetour, GetHookDiagnostics | Inspect single hooks, multi-mod target chains, pre-existing detours, and global diagnostics |
