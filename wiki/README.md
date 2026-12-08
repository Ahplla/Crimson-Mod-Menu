# Crimson Mod Menu

Crimson Mod Menu brings mod settings, host-managed persistence, managed logging, multi-mod safe hooks, memory scanning, custom pages, and game overlays into Crimson Desert through a menu styled to match the game. Players manage compatible mods in one place, while mod authors build on a unified versioned API.

This Wiki describes product version 1.3.0, API version 1, and registration ABI version 1. The [Versions and Compatibility](Versions.md) page explains how these versions relate and how Crimson Mod Menu preserves backward compatibility.

The host, the public API headers, the C++ SDK, this Wiki and its usage examples are available under the MIT License; the repository LICENSE holds the complete terms. Mods keep their own license.

## What you can do

Browse registered mods, adjust settings, assign keyboard and gamepad bindings, edit text, choose files and fonts, and manage overlay visibility and order. Compatible mods can also use host-managed INI persistence, automatic rotated logging, multi-mod chained hooks, memory signature scanning, confirmation dialogs, interactive custom pages, custom settings rows, charts, and Toast notifications.

The default menu shortcut is F5. On an Xbox style controller, hold LB and press View. The menu supports keyboard, mouse, and gamepad navigation, with prompts that follow the active input device. Hold F6, or RB + View, for the [radial quick menu](Radial-Menu.md), which changes common mod settings from a wheel without opening the full menu.

## Getting the SDK from GitHub & choosing an API style

Players download only CrimsonModMenu.asi from [Nexus Mods](https://www.nexusmods.com/crimsondesert/mods/4701) or [GitHub Releases](https://github.com/dofo7777/Crimson-Mod-Menu/releases) and place it in the game's bin64 folder. Mod authors download the header files directly from the [Crimson Mod Menu GitHub repository](https://github.com/dofo7777/Crimson-Mod-Menu), inside the [include folder](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include) for C++ and C, or the [sdk bsx_lua folder](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/sdk/bsx_lua) for BSX Lua:

| Integration path | Exact GitHub source files to download | Recommendation |
| --- | --- | --- |
| Latest C++ SDK | All five headers from the [include folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include): [crimson_mod_menu.hpp](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu.hpp), [crimson_mod_menu_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api.h), [crimson_mod_menu_api_query.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api_query.h), [crimson_mod_menu_enable_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_enable_api.h), and [crimson_mod_menu_version.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_version.h) | Recommended for all new C++ mods; encapsulates thread safety, memory safety, callback exception containment, teardown barriers, RAII handles, host persistence, logging, and managed hooks |
| Legacy 1.1.0 C++ SDK | The same five headers from the [include folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include), using crimson::Client and crimson::Mod | Fully supported with zero code changes when upgrading an existing mod |
| C API | Four C headers from the [include folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include): [crimson_mod_menu_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api.h), [crimson_mod_menu_api_query.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_api_query.h), [crimson_mod_menu_enable_api.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_enable_api.h), and [crimson_mod_menu_version.h](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/include/crimson_mod_menu_version.h) | Best for pure C projects or custom FFI bindings |
| BSX Lua SDK | [crimson_menu.lua](https://github.com/dofo7777/Crimson-Mod-Menu/blob/master/sdk/bsx_lua/crimson_menu.lua) from the [sdk bsx_lua folder on GitHub](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/sdk/bsx_lua), placed into your script's lib folder | Best for BSX Lua scripts |

## AI Integration Skill

Mod authors using AI coding assistants can install the integration skill located in the [sdk skills crimson-mod-menu-integration folder](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/sdk/skills/crimson-mod-menu-integration) (repository path sdk/skills/crimson-mod-menu-integration). It provides ABI negotiation templates, an option mapping worksheet, an INIMETA & INI Master migration checklist, and a local Windows x64 probe.

1. Download or copy the entire sdk/skills/crimson-mod-menu-integration folder from the repository.
2. Place the folder into your assistant's skills directory:
   1. Claude Code: ~/.claude/skills/crimson-mod-menu-integration for user scope, or .claude/skills/crimson-mod-menu-integration inside a mod project.
   2. Codex: $CODEX_HOME/skills/crimson-mod-menu-integration, or ~/.codex/skills/crimson-mod-menu-integration when CODEX_HOME is unset.
   3. Antigravity or Gemini: ~/.gemini/antigravity/skills/crimson-mod-menu-integration, or .agent/skills/crimson-mod-menu-integration inside a workspace.
3. For a prompt only setup without installing a skill folder, paste sdk/skills/crimson-mod-menu-integration/SKILL.md and references/MIGRATION_GUIDE.md into CLAUDE.md, AGENTS.md, or the start of your prompt.
4. Open your mod project in the assistant and invoke /crimson-mod-menu-integration in Claude Code, or $crimson-mod-menu-integration in Codex and Antigravity, to scaffold or verify your integration. See [Installation](Installation.md) and [API Quickstart](Quickstart.md) for SDK setup details.

Code examples across this documentation include an interactive switcher bar so you can compare the Latest C++ SDK, Legacy 1.1.0 C++ SDK, and C API side by side. See [API Quickstart](Quickstart.md) and [C++ Client and Helpers](Cpp.md) for step-by-step setup instructions.

## Reading order

### Part 1: Player guide

| # | Page | What it covers |
| --- | --- | --- |
| 1 | [Installation](Installation.md) | Requirements, placement, first launch, updates, and removal |
| 2 | [Usage](Usage.md) | Navigation, settings, saving, search, text entry, and overlays |
| 3 | [Configuration](Configuration.md) | Every host configuration option and its default |
| 4 | [Callback Timeouts](Callback-Timeouts.md) | Callback time limits, recovery, and fault behavior |
| 5 | [Troubleshooting](Troubleshooting.md) | Practical checks for loading, input, persistence, and integration |

### Part 2: Mod author quickstart and recommended host services

Start here to connect, register, persist settings, write rotated logs, and install multi-mod safe hooks with minimal boilerplate.

| # | Page | What it covers |
| --- | --- | --- |
| 6 | [API Quickstart](Quickstart.md) | Connecting, registering, host persistence, managed logging, and managed hooks |
| 7 | [Host Persistence](Host-Persistence.md) | Automatic INI saving by the host, stored files, and reading values at startup |
| 8 | [Managed Logging](Logging.md) | Per-mod rotated logs in host format, custom retention, and host crash capture |
| 9 | [Hooks and Memory Scanning](Hooks-and-Scanning.md) | Abstract PE64 scanner, RTTI vtable lookup, multi-mod chained hooks, and diagnostics |
| 10 | [Enabling Mods](Enabling-Mods.md) | The player's enable switch, state queries, listeners, and automatic hook pausing |

### Part 3: Settings, controls, and user interaction

Build complete native-style settings pages, keybindings, hotkeys, quick wheel entries, and player feedback.

| # | Page | What it covers |
| --- | --- | --- |
| 11 | [Registration](Registration.md) | Mod identity, metadata, callbacks, and lifetime |
| 12 | [Settings](Settings.md) | Tabs, sections, item definitions, values, and persistence |
| 13 | [Controls](Controls.md) | All 25 control types and their constraints |
| 14 | [Actions and Layout](Actions-and-Layout.md) | Page shortcuts, leading row icons, wide action rows, and descriptions |
| 15 | [Bindings](Bindings.md) | Keyboard and gamepad values, capture, and filtering |
| 16 | [Hotkey Listeners](Hotkeys.md) | Automatic keyboard and controller callbacks, live rebinding, and cleanup |
| 17 | [Radial Quick Menu](Radial-Menu.md) | Opting controls into the quick wheel with toggle or multi-state feedback |
| 18 | [Tooltips](Tooltips.md) | Short hover and focus hints on setting rows, limits, and languages |
| 19 | [Toasts](Toasts.md) | Mod initiated notifications, styles, timing, and cleanup |
| 20 | [Dialogs](Dialogs.md) | Confirmation, input, and knowledge popups with result callbacks |
| 21 | [Charts](Charts.md) | Line, area, and bar charts on settings rows with streamed samples |

### Part 4: High customization and extensions

Extend beyond standard settings with live updates, custom pages, overlays, typography, audio, localization, external configs, and Lua integration.

| # | Page | What it covers |
| --- | --- | --- |
| 22 | [Updates](Updates.md) | Refresh scopes, content replacement, scroll control, and visibility |
| 23 | [Custom Pages and Rows](Pages.md) | Custom pages, custom rows, input events, and visible items |
| 24 | [Overlays](Overlays.md) and [Managed files](Managed-Files.md) | Layer registration, ordering, drawing, display context, and per-mod file hosting |
| 25 | [Text and Editors](Text.md) | Text drawing, interactive editors, styling, and edit results |
| 26 | [Fonts](Fonts.md) | Font selection and game font operations |
| 27 | [Audio](Audio.md) | Native menu sounds, volume, playback operations, and lifetime |
| 28 | [Localization](Localization.md) | Supported language codes and localized content |
| 29 | [External INI Workflow](External-INI.md) | Custom file persistence when a mod owns its own INI format |
| 30 | [BSX Lua Integration](BSX-Lua.md) and [Lua SDK](BSX-Lua-SDK.md) | Automatic MCM conversion, configuration, damage example and service compatibility |

### Part 5: SDK, compatibility, and reference

| # | Page | What it covers |
| --- | --- | --- |
| 31 | [C++ Client and Helpers](Cpp.md) | C++ client objects, setting helpers, managed service wrappers, and ownership |
| 32 | [Examples](Examples.md) | Working settings, persistence, logging, hooks, overlays, editors, dialogs, and fonts |
| 33 | [Safety](Safety.md) | Unsafe integration patterns, consequences, and safer alternatives |
| 34 | [Versions and Compatibility](Versions.md) | Version dimensions, append-only v1 guarantees, and what the host handles for you |
| 35 | [API Reference](Reference.md) | Complete v1 operation index and exported entry points |

## Integration model

A mod registers its identity and callbacks. The menu requests the mod's name, tabs, and settings when the player needs them. Setting changes reach the mod through callbacks, while host-managed persistence, logging, and hooking handle files, log rotation, signature scanning, and multi-mod hook chaining automatically. Custom drawing uses the render context supplied by the menu.

Each mod owns its gameplay behavior. Crimson Mod Menu supplies presentation, interaction, managed runtime services, and the API that connects them.
