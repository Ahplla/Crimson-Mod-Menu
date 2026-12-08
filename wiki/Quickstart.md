# API Quickstart

The API uses a C compatible function table. A mod can call this table directly or use the [C++ client](Cpp.md). Both approaches use API version 1 and the same registered mod state.

For BSX Lua scripts, [BSX Lua Integration](BSX-Lua.md) describes the recommended shared UI and settings service route, a Safe tier panel example, and optional direct Native FFI calls.

The public SDK uses the MIT License. Independent mods can use their own license, including proprietary terms.

## 1. Connect to the host

Wait until CrimsonModMenu.asi is loaded, then resolve CrimsonModMenu_GetApi. Perform this work during normal mod initialization after the module loader has completed its callbacks. Optionally, C++ mods can call crimson::RequireHost from the [C++ client](Cpp.md) to wait for the host and show a localized installation or ASI loader prompt if CrimsonModMenu.asi is missing or not loaded.

| Argument | Value |
| --- | --- |
| api_version | CRIMSON_MOD_MENU_API_VERSION_1, equal to 1 |
| out_api | Writable storage for CrimsonModMenuApiV1 |
| out_size | sizeof(CrimsonModMenuApiV1) |

A result of 1 supplies the table and reports its copied size in struct_size. Zero initialize the table, validate API version 1 and the complete member prefix described in [Versions](Versions.md), then use CRIMSON_API_HAS for any feature you require. The C++ Client performs validation during Connect. A result of 0 leaves the destination unchanged; verify the version, destination and capacity. Retry connection after a delayed host load.

Keep the table while the host remains loaded. Acquire a fresh table after the host reloads.

## 2. Enable managed logging and host persistence

Before registering UI or hooks, opt into Crimson Mod Menu's managed runtime services so you do not need to write custom INI parsers or log file rotators:

1. Call configure_mod_log (or mod.ConfigureLog(5, CRIMSON_LOG_INFO)) to configure rotated logging inside CrimsonModMenu\<mod_id> using the host timestamp format, keeping 5 files by default or any custom count up to 100. You can also call log_mod_message directly without configuring first to use the defaults.
2. Call enable_host_persistence (or mod.EnableHostPersistence()) so the host automatically saves and restores your mod's settings under CrimsonModMenu\<mod_id>. Read saved startup values with get_stored_value (or mod.GetStoredValue).

See [Managed logging](Logging.md) and [Host persistence](Host-Persistence.md) for all options. If you need a custom INI layout later, see [External INI workflow](External-INI.md).

## 3. Register your mod and expose settings

Initialize CrimsonModRegistration with zero values, then populate the identity, size, and callbacks.

| Field | Example value or role |
| --- | --- |
| abi_version | CRIMSON_MOD_SETTINGS_ABI_VERSION, equal to 1 |
| struct_size | sizeof(CrimsonModRegistration) |
| mod_id | example_mod |
| fallback_name | Example Mod |
| mod_version | 1.0.0 |
| mod_author | Your display name |
| user_data | Your persistent mod state |
| get_tabs | Supplies the settings tabs |
| get_tab_content | Supplies each tab's sections and settings |
| on_setting_changed | Applies values to the mod's working state |
| on_save_config | Optional when using host persistence; receives saved snapshot |

Call register_mod with the registration descriptor. A result of 1 means the host accepted it. Return a positive result from each successful query callback and keep returned arrays and strings in persistent mod-owned storage while the host consumes the response. [Registration](Registration.md) and [Controls](Controls.md) cover all metadata and control types.

## 4. Install multi-mod safe hooks with the scanner

When your mod hooks a game function or virtual table slot, route hooks through Crimson Mod Menu's unified scanner and managed hook engine:

1. Describe the target with CrimsonScanRequest (IDA pattern with wildcards and pipe alternatives, or raw bytes and mask) and set CRIMSON_SCAN_REQUIRE_UNIQUE and CRIMSON_SCAN_REQUIRE_FUNCTION_START so updates fail closed on missing or ambiguous targets.
2. Describe the detour with CrimsonHookRequest and set CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD so turning the mod off in the menu automatically pauses its hooks.
3. Call scan_and_install_hook (or mod.ScanAndInstallHook). Multiple mods hooking the same function are chained automatically and can unload in any order without breaking each other.

See [Hooks and memory scanning](Hooks-and-Scanning.md) for export hooks, RTTI vtable hooks, batch transactions, priorities, and chain diagnostics.

## 5. Apply changes and verify

When the player changes a setting, on_setting_changed receives the tab key, item key, and new CrimsonSettingValue. Update your working state, log key milestones via log_mod_message, and keep get_tab_content aligned with your current state.

Open the menu, select your mod, change the setting, save, and restart the game. Confirm that host persistence restores the saved value, that your log file appears inside CrimsonModMenu\<mod_id>, and that disabling the mod in the mod list cleanly pauses hooks flagged with CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD.

## 6. Finish the lifetime cleanly

Close active custom pages and dialogs while their callbacks remain valid. Destroy text editors on the render callback thread. Stop new host calls and call unregister_mod (or mod.Unregister()), which automatically removes all managed hooks and flushes and closes the mod's managed log before you release state or unload.
