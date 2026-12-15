# BSX Lua Integration

This local preview of Crimson Mod Menu automatically presents BSX Lua panels and Mod Configuration Menus created with bsx.ui.panel and bsx.ui.mcm. Existing scripts retain their normal callbacks and settings. Safe scripts need no FFI or Native approval to display controls. The optional [Lua SDK](BSX-Lua-SDK.md) helps new scripts validate configuration, apply changes and clean up resources.

The preview has not been released. Adapter tests and the official BSX Lua runner with a simulated world cover conversion and script behavior. Live game damage, native provider discovery, input coexistence and shutdown still need in-game validation.

## Installation and compatibility

Install official CDAL and BSX packages separately, including BSX.Lua.dll and its dependencies. BSX 0.4.0, shipped with CDAL 0.8.0, already exports bsx_get_service. CDAL 0.8.1 keeps that BSX runtime version. Older installations may lack the export or required services.

1. Install official [CDAL](https://www.nexusmods.com/crimsondesert/mods/4659) and [BSX Lua](https://www.nexusmods.com/crimsondesert/mods/4660).
2. Install the preview CrimsonModMenu.asi in the game's bin64 directory.
3. Place each Lua mod in its own folder beneath BSX\scripts, with script.json and main.lua.
4. Start the game. Eligible panels and settings appear as ordinary mods in Crimson Mod Menu.

The damage example additionally requires Changes approval and [Lua] ServerCommands=1 in BSX.Lua.dll.ini. Follow the official BSX approval workflow for the installed folder. Editing the SDK or script changes the approval digest; editing top-level settings.ini does not. The example selects Lua API 4 and needs no Native permission.

Product versions, Lua API levels, BSX service versions, the Crimson Mod Menu API version and the registration ABI are independent. BSX.Lua.UI/5 does not require lua_api 5. Crimson Mod Menu continues using its single CrimsonModMenuApiV1 table: this preview has 119 operations, 960 bytes on Windows x64, with API version 1. [Versions](Versions.md) documents compatible prefixes.

## Display and controls

Each script becomes one mod, and its first six eligible panels become individual tabs. Remaining panels share a More panels tab, respecting the host's seven-tab limit. Loaded scripts with settings.ini entries and no eligible panel receive a Settings tab. Complete BSX Lua UI v5 lists can use the [searchable picker](Usage.md#search) above 256 options. The service limits listboxes to 2,048 items and 128 KiB of list data. An unselected list can also show a leading None entry. Selecting a result still submits its original zero-based BSX index.

| BSX content | Crimson Mod Menu presentation |
| --- | --- |
| Checkbox | Toggle |
| Slider and float drag | Slider with the published range |
| Combo and listbox | Dropdown with 0-based selection; unselected controls show None and listbox categories use & |
| Button | Independent row, including original Save and Reset actions |
| Input text and hotkey text | Text field; hotkeys remain BSX chord strings |
| Multiline text | Multiline input |
| Color picker | Color control |
| Progress | Read-only progress |
| Text, headings and table cells | Text rows |
| Pinned HUD panel | Excluded |
| Unsupported widget | Explanatory text |

Converted values enter through the shared menu action path: menu and wheel changes submit the same BSX widget and restore the snapshot's published value until a later snapshot arrives. Text fields, hotkeys, multiline input, read-only controls and explanatory rows stay out of the wheel. Switches, sliders, action buttons, dropdowns and color pickers can use the existing favorites flow. Current BSX snapshots expose no radial-only preference, so conversion does not infer one from labels. Keep panel titles, control labels and duplicate order stable when existing favorites should survive reloads.

Nested sections, tabs and tables become readable rows. Custom drawing, images, HUD rendering and BSX themes are not reproduced. This preview converts settings and actions; BSX retains its other overlay features.

## Services and data ownership

| Service | Role |
| --- | --- |
| BSX.Lua.UI/5 | snapshot supplies panels; submit_action queues actions for FRAME; copy_list_items supplies complete listbox options |
| BSX.Lua.Settings/1 | list_entries inspects settings.ini; set_entry atomically updates an entry while preserving other keys and comments |
| BSX.Status/1 | Reports loaded scripts, including those without a panel; script entries identify folders as scripts\<folder> |
| BSX.ExternalMenu.State/1 | Optional external-menu capture coordination supplied by a BSX plugin |
| BSX.Lua.Console/1 | BSX-plugin access to console operations such as :reload; unavailable through standalone lookup |

Validate struct_size, api_version and every required function pointer. Use owned heap storage for snapshots: a panel is about 72 KiB, approximately 4.6 MiB at the 64-panel cap. Fetch listbox entries with copy_list_items and require their version to match the panel snapshot.

Panel owner identifies the script folder, capped at 63 bytes. Ambiguous full-length owner names are excluded from panel conversion. The settings service exposes at most 64 visible entries. Full-length fields that may have been truncated are read-only to avoid writing ambiguous keys or partial values.

Copy strings before returning from menu callbacks. BSX executes queued Lua callbacks on FRAME, and Crimson Mod Menu observes later snapshots. Queue acceptance does not prove execution or disk persistence. Script reload changes native panel and widget identities, so pending actions for an older instance are discarded.

Never register an ffi.cast Lua callback directly in Crimson Mod Menu. Menu threads and Lua reload can cause concurrent VM entry or a stale callback jump. Use BSX action delivery and owned native snapshots. bsx.bus and bsx.export are script communication facilities; they do not turn an ASI into a Lua provider.

## Persistence

MCM and panel controls retain the script's behavior. A Save button normally calls bsx.config.save; Reset owns the script's defaults. The service snapshot does not publish the original schema's section, key, default, Save role or Reset role. Conversion preserves actual buttons and callbacks instead of assigning semantics based on their labels.

For configuration-only scripts, changing a Settings row calls set_entry and atomically writes settings.ini. The running script reloads with the default HotReload=1 setting. With HotReload=0, restart or use :reload followed by the script folder in the BSX console. This standalone preview cannot request Console service reload.

Save only through the script's ownership path or the atomic settings service. Rewriting an INI from visible rows can erase entries outside a bounded listing or an unvisited tab. Report write failures and retain the complete previous configuration.

## Input coordination and native lifetime

BSX.ExternalMenu.State/1 uses bsx_overlay_state_service_v1 with an is_open callback. When CrimsonModMenu.asi detects an existing BSX\plugins directory at startup, it verifies and extracts the embedded companion BSX plugin (CrimsonModMenu.BsxBridge.dll) in memory and writes it atomically into BSX\plugins without creating BSX folders when BSX is absent. The companion plugin queries CrimsonModMenu_GetApi from CrimsonModMenu.asi and publishes the open state cleanly: it prefers the built-in BSX.ExternalMenu.Host/1 service (register_external_menu and unregister_external_menu) so BSX owns the proxy and drains cross-thread is_open calls during teardown, and falls back to raw register_service when running on older BSX builds.

If BSX was installed without restarting or the companion plugin could not be overwritten while loaded, CrimsonModMenu.asi still functions through read-only bsx_get_service lookup and updates the companion plugin on the next launch.

A Windows module reference keeps code mapped, not the provider context or Lua VM alive. Arbitrary native BSX.Lua.dll hot unloading is unsupported in this preview. Normal script hot reload is handled through published service data.

unregister_mod does not drain callbacks already dispatched. Keep native callback state until complete quiescence or the remaining host lifetime, and stop new service calls before provider teardown. Avoid fixed delays as a substitute for completion. [Safety](Safety.md) describes borrowed data, unloading races and thread requirements.

## Native hook coexistence

Crimson Mod Menu keeps its independent entry hooks through its per-target W^X relay chain, with no hard dependency on CDAL.

When the official CDAL runtime is loaded, Crimson Mod Menu optionally probes CDAL's read-only inspection exports at runtime:

1. Original-byte scanning: the memory and signature scanner reads original unpatched bytes through cdal_read_original when CDAL has active hooks so prologue signatures and instruction resolution stay accurate.
2. Conflict & multi-hook inspection: before installing an inline hook, Crimson Mod Menu queries cdal_hook_count and cdal_hook_at to log existing CDAL hooks or patches at the target and honor CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR.
3. Safe pass-through teardown: when the last managed hook leaves a target, teardown checks whether the entry bytes still match what Crimson Mod Menu wrote and whether CDAL has an active hook at that target. If another hook chained on top or CDAL hooks the target, teardown keeps the relay as a pass-through instead of overwriting entry bytes.

[Hooks and scanning](Hooks-and-Scanning.md) describes the guarantees within Crimson Mod Menu's managed chain. The Lua damage example uses BSX gameplay hooks backed by CDAL and registers or reapplies its scaling on world_ready, including after save and load.

## Troubleshooting

| Symptom | Check |
| --- | --- |
| No Lua mods appear | BSX 0.4.0 or newer, loaded BSX.Lua.dll, compatible services and eligible content |
| HUD is absent | Pinned HUD-only panels are excluded |
| Options temporarily unavailable | Listbox snapshot and option versions must agree |
| Action reverts | Script reload, provider refusal, queue capacity or the script's callback result |
| INI changes wait until restart | HotReload=0 requires console reload or restart |
| Damage helper refuses | Changes approval, current static-file digest, ServerCommands=1 and a ready game world |
| Changes disappear after restart | Use the script's Save button and check its result |
| Lua captures input while the menu is open | Confirm BSX\plugins\CrimsonModMenu.BsxBridge.dll was installed and loaded after restart |

## Licenses

CDAL and BSX use the CDAL and BSX Source-Available License 1.0. About → Licenses and the accompanying Licenses.txt retain their attribution and full terms. Unmodified CDAL and BSX build headers remain under LicenseRef-CDAL-BSX-Source-Available-1.0 with upstream copyright and license notices intact, including bsx service declarations included under express section 3 authorization from the upstream author. Official runtime archives are installed separately. The independent Crimson Mod Menu integration, interop layer, example mod and Lua SDK remain under the project's MIT license.
