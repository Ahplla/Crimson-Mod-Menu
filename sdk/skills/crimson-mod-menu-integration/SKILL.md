---
name: crimson-mod-menu-integration
description: Integrate Crimson Desert ASI mods with Crimson Mod Menu, migrate from INIMETA or INI Master, convert JSON overrides to ASI settings, and validate x64 ABI compatibility locally.
---

# Crimson Mod Menu Integration

Use the mod's current behavior and project rules as the starting point. Locate the Crimson Mod Menu SDK in the mod's dependencies or a local checkout of the [official Crimson Mod Menu repository](https://github.com/dofo7777/Crimson-Mod-Menu). Match public headers to the intended host, consult the corresponding wiki documentation for contract rules, and retain applicable license notices when vendoring headers.

| Task | Start here |
| --- | --- |
| New ASI mod | wiki/Quickstart.md, tests/sample_mod, and wiki/Cpp.md. Prefer crimson::App, crimson::Setting, crimson::ModRunner, host persistence, and managed logging. |
| Migrate INIMETA or INI Master, or convert JSON to ASI | [Migration and External INI](references/MIGRATION_GUIDE.md). Map all existing keys, ranges, hotkeys, and gameplay application points before wiring controls. |
| Maintain, fix, or update an integration | Trace affected registration, callbacks, and capabilities against the target SDK headers (include/crimson_mod_menu_api.h and include/crimson_mod_menu.hpp). Check wiki/Troubleshooting.md for runtime issues. |

Open only the references relevant to the task. Paths in the table below are relative to the Crimson Mod Menu repository root.

| Topic | Where to look |
| --- | --- |
| Connection, ABI, and versions | include/crimson_mod_menu.hpp, include/crimson_mod_menu_api.h, include/crimson_mod_menu_api_query.h, include/crimson_mod_menu_version.h, wiki/Versions.md, wiki/Cpp.md |
| Registration, controls, and safety | wiki/Registration.md, wiki/Settings.md, wiki/Controls.md, wiki/Safety.md, tests/sample_mod/sample_mod.cpp |
| Persistence, files, and logging | wiki/Host-Persistence.md, wiki/External-INI.md, wiki/Managed-Files.md, wiki/Logging.md |
| Input, localization, and enable state | wiki/Bindings.md, wiki/Hotkeys.md, wiki/Localization.md, wiki/Enabling-Mods.md, include/crimson_mod_menu_enable_api.h |
| Drawing, custom pages and key hints | wiki/Rendering.md, wiki/Drawing-API.md, wiki/Overlays.md, wiki/Pages.md, wiki/Actions-and-Layout.md |
| Hooks and memory scanning | wiki/Hooks-and-Scanning.md, wiki/Callback-Timeouts.md |

## Core Rules

1. Never connect inside DllMain: initialize outside the Windows loader lock (for example via crimson::ModRunner).
2. For manual API negotiation, pass GetModuleHandleW(L"CrimsonModMenu.asi") explicitly and zero-initialize CrimsonModMenuApiV1. Use [Connection.hpp](assets/Connection.hpp) to validate all advertised slots. Check CRIMSON_API_HAS(api, member) for optional calls and keep the host loaded while using its pointers.
3. Preserve standalone mode when the host is absent or incompatible. For raw registration, use crimson::v1::ModHostSession only if the target header provides it (wiki/Cpp.md). Keep mod_id alive through unregistration.
4. Keep callbacks fast and exception safe: catch all C++ exceptions at the ABI boundary, move heavy work and disk I/O off UI and render callbacks, and drain or stop callbacks before freeing state on shutdown (unregister_mod, never CrimsonModMenu_Shutdown).
5. Choose the right persistence model: prefer host managed persistence (EnableHostPersistence & GetStoredValue) for new mods; use mod owned INI + set_discard_callback (or crimson::App::OnSaveEntries) only when preserving an existing INI path, comments, or external editing contract.
6. Verify locally: build changed native code for Windows x64, run [Validate-Integration.ps1](scripts/Validate-Integration.ps1) against the target SDK when negotiation, ABI, drawing, or template behavior changes, and verify edited settings, Save, Discard, Reset, and restart persistence in game.

The offline probe checks drawing and text measurement on matching SDKs, capability discovery on shorter API tables, callable retired slots and callback cleanup. Use a game run to verify actual rendering. See [Integration Prompt and Probe Usage](references/INSTALLATION.md) for prompt setup and local probe commands.

## Localizing mod settings

Preserve existing translations and fallback text. Use the canonical codes in wiki/Localization.md (for example, por-br for pt-BR) and the resolved lang_code from each callback. Keep setting IDs and option indices stable across languages.

When available, use ItemBuilder::LocalizedOptions for complete label lists in the original order. With older headers or custom C callbacks, supply localized constraints.options in get_tab_content. Fall back to the original list if a translation is incomplete.

For a small change, check the affected labels and fallback. A full language sweep is optional and most useful for a migration or a change to shared lookup logic.

## Drawing compatibility

Check set_draw_layer and submit_draw_commands. Retired slots can return zero even with valid addresses. Keep buffers, styles and descriptors alive through Flush or Client::Submit. Check the result and provide a simpler fallback.

Use DrawList, Client::Text and get_font_info. For custom text, apply App::ApplyMinFontSize before measurement and drawing when available. In C, set struct_size to sizeof(CrimsonFontSizeInfo) and use min_font_size only if get_font_size_info succeeds.

CMM 2.2.1 uses D3D12 UI Hook and still reports CRIMSON_OVERLAY_BACKEND_PRESENT. Use command layers for content that must appear with the menu. In native callbacks, release buffer references on before_resize and never call Present or resize the swap chain.

See [drawing limits](../../../wiki/Drawing-API.md) for GPU effects and offscreen surfaces (@aux and @aux2). Game-frame layers and read-only @background sampling need a usable frame copy. Handle missing frames. The API provides no CPU pixel readback.

For [split charts](../../../wiki/Charts.md), keep up to four series in order and clear both bounds for independent scales. Set both bounds for percentages (0 to 100). Retry without CRIMSON_CHART_SPLIT_SERIES on older hosts.

## Custom pages and embedded controls

Use set_tab_custom_page to replace one tab or set_mod_custom_page for direct entry from the mod list. Check optional slots and clear bindings or unregister before freeing user_data.

In on_render, use draw_control for registered settings in virtual 1920 × 1080 coordinates. Keep host callbacks and localization. Use focus_control and CRIMSON_CONTROL_STATE_EXIT_* for navigation. Check both scroll functions and call end_scroll_area exactly once per successful begin_scroll_area.

See [custom pages](../../../wiki/Pages.md) for layout flags, draw_keyguide, draw_tab_bar, draw_section_header, draw_panel_sheet, draw_scrollbar, get_theme_palette and per-control examples.
