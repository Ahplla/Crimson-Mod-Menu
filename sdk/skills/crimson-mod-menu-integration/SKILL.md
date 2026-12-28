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
| Overlay backend, key hints and function icons | wiki/Overlays.md, wiki/Actions-and-Layout.md, wiki/Pages.md |
| Hooks and memory scanning | wiki/Hooks-and-Scanning.md, wiki/Callback-Timeouts.md |

## Core Rules

1. Never connect inside DllMain: initialize outside the Windows loader lock (for example via crimson::ModRunner).
2. Negotiate safely: pass GetModuleHandleW(L"CrimsonModMenu.asi") explicitly, zero initialize CrimsonModMenuApiV1, check CRIMSON_API_HAS(api, member) before calling optional operations, and keep CrimsonModMenu.asi loaded while API pointers are in use. Use [Connection.hpp](assets/Connection.hpp) when extra validation across all advertised pointer slots in the target SDK is needed (it inspects candidate.struct_size dynamically without hardcoded member lists).
3. Support standalone fallback when appropriate: if CrimsonModMenu.asi is absent or incompatible and the mod supports standalone mode, fall back cleanly without crashing.
4. Keep callbacks fast and exception safe: catch all C++ exceptions at the ABI boundary, defer heavy gameplay or disk I O off UI & render callbacks, and drain or stop callbacks before freeing state on shutdown (unregister_mod, never CrimsonModMenu_Shutdown).
5. Choose the right persistence model: prefer host managed persistence (EnableHostPersistence & GetStoredValue) for new mods; use mod owned INI + set_discard_callback (or crimson::App::OnSaveEntries) only when preserving an existing INI path, comments, or external editing contract.
6. Verify locally: build changed native code for Windows x64, run [Validate-Integration.ps1](scripts/Validate-Integration.ps1) against the target SDK when negotiation, ABI, drawing, or template behavior changes, and verify edited settings, Save, Discard, Reset, and restart persistence in game.

The offline probe checks drawing and text measurement on matching SDKs, capability discovery on shorter API tables, callable retired slots and callback cleanup. Use a game run to verify actual rendering. See [Integration Prompt and Probe Usage](references/INSTALLATION.md) for prompt setup and local probe commands.

## Localizing mod settings

Preserve existing translations and fallback text. Use the canonical codes in wiki/Localization.md (for example, por-br for pt-BR) and the resolved lang_code from each callback. Keep setting IDs and option indices stable across languages.

When available, use ItemBuilder::LocalizedOptions for complete label lists in the original order. With older headers or custom C callbacks, supply localized constraints.options in get_tab_content. Fall back to the original list if a translation is incomplete.

For a small change, check the affected labels and fallback. A full language sweep is optional and most useful for a migration or a change to shared lookup logic.


## Drawing compatibility

Check set_draw_layer and submit_draw_commands before registering a command overlay. Use Client::Text, Client::Submit and the target free TextEditor::Draw overload. Use get_font_info for copied family metadata. Keep text, image memory and styles valid through submission. The retired drawing functions still have addresses and return zero, so check the replacement functions directly. The main crimson_mod_menu.hpp header provides reusable surfaces for prepared images. See [drawing layers](../../../wiki/Overlays.md).

Use crimson::DrawList for batched text, lines, rectangles, rounded rectangles, ellipses, BGRA images and polygon paths. Use PathBuilder for lines, quadratic and cubic Bezier curves, and arcs; curves are flattened into line segments before submission. Keep text, image pixels, path points and paint data alive until Client::Submit returns.

The GPU command sink supports two-stop gradients, with axis, radial and conic modes and clamp, repeat or mirror tiling through CrimsonDrawPaint. Gradient parameters affect only the dedicated GradientRect command; gradient fields attached to Line, Rect, or Ellipse do not make those primitives gradient filled. It also supports Normal, Multiply, Screen, Add, DstOut, DstIn and SrcIn blend modes through CrimsonDrawPaint. The C++ DrawList Paint options expose blend parameters for supported primitives and gradient parameters for GradientRect. Check submission results and keep a simpler fallback for older hosts. Rectangular Clip, ClipEllipse and ClipPath scopes support eight combined nested scopes, including up to four polygon paths with at most 32 points each, on both GPU routes. Transform and opacity scopes currently require the Surface callback path.

Do not rely on DrawList layer filters, game-frame sampling, or named offscreen surfaces for visible effects: those command kinds are rejected by the host. The SDK types are available, but GPU layer blur, drop shadow, color matrix, backdrop blur, named render-to-texture surfaces and pixel readback are not executable through the drawing API. A crimson::Surface can still hold a CPU prepared image, which DrawList::Image submits as ordinary BGRA pixels; its CPU image operations do not provide a GPU layer filter or game-frame backdrop. Mesh supports indexed GPU triangles with per-vertex color and UV data and caller supplied BGRA texture pixels. ClipPath accepts closed polygons with three to 32 points; PathBuilder curves can be flattened first. See [drawing layers](../../../wiki/Overlays.md) and [rendering support](../../../wiki/Rendering.md).

For independent plots, set CRIMSON_CHART_SPLIT_SERIES on a chart with up to four series. For independent scales leave both fixed bound flags clear. For percentage panels set both limits explicitly to 0 and 100. Preserve the original series order. Retry with the split flag cleared when supporting older hosts. See [charts](../../../wiki/Charts.md).

## Custom pages, custom tabs, and embedded controls

1. Custom settings tabs and direct mod entry pages: use set_tab_custom_page (App::SetTabCustomPage) to replace a single tab's content area while keeping the top tab bar interactive, or set_mod_custom_page (App::SetModCustomPage) to open directly into a third-level custom page from the mod list (Esc or B returns straight to the mod list). Use CrimsonCustomPageOptions.flags to pick CRIMSON_PAGE_DEFAULT, CRIMSON_PAGE_TRANSPARENT, CRIMSON_PAGE_NO_TABBAR (keeps base frame without top tab bar), or CRIMSON_PAGE_FULLSCREEN (full third-level canvas area with bottom keyguide and Esc back). Check CRIMSON_API_HAS before calling either operation and clear bindings or unregister before releasing user_data.
2. Embedded controls: call draw_control (App::DrawControl) inside on_render of a custom page, custom tab, or custom row to render any registered single-row setting item inside a virtual 1920 by 1080 rectangle. Registered defaults, callbacks, localization, keybind capture, text editing, and unclipped popups remain host-managed.
3. Shared focus, keyguides, layout widgets, and theme palette: use focus_control (App::FocusControl) together with CRIMSON_CONTROL_STATE_EXIT_UP, DOWN, LEFT, and RIGHT return flags for keyboard and controller navigation (collapsible draw_section_header and draw_keyguide also participate automatically in up/down focus and Enter/A activation), draw_keyguide (App::DrawKeyguide) for keyguide icons or buttons, begin_scroll_area / end_scroll_area (App::BeginScrollArea / EndScrollArea) or draw_scrollbar for clipped scrollable containers with auto-scroll-into-view, draw_tab_bar, draw_section_header, and draw_panel_sheet for tab and panel layouts, and get_theme_palette (App::GetThemePalette) to match menu colors. See [custom pages](../../../wiki/Pages.md).
