# Crimson Mod Menu

Crimson Mod Menu brings mod settings, custom pages, and game overlays into Crimson Desert through a menu styled to match the game. Players manage compatible mods in one place, while mod authors provide settings and behavior through a versioned API.

This Wiki describes product version 1.0.0, API version 1, and registration ABI version 1. The [Versions](Versions.md) page explains how these versions relate.

The host, the public API headers, the C++ SDK, this Wiki and its usage examples are available under the MIT License; the repository LICENSE holds the complete terms. Mods keep their own license.

## What you can do

Browse registered mods, adjust settings, assign keyboard and gamepad bindings, edit text, choose files and fonts, and manage overlay visibility and order. Compatible mods can also provide confirmation dialogs, interactive custom pages, and custom settings rows, charts and Toast notifications.

The default menu shortcut is F5. On an Xbox style controller, hold LB and press View. The menu supports keyboard, mouse, and gamepad navigation, with prompts that follow the active input device. Hold F6, or RB + View, for the [radial quick menu](Radial-Menu.md), which changes common mod settings from a wheel without opening the full menu.

## Player guide

| Page | What it covers |
| --- | --- |
| [Installation](Installation.md) | Requirements, placement, first launch, updates, and removal |
| [Usage](Usage.md) | Navigation, settings, saving, search, text entry, and overlays |
| [Radial quick menu](Radial-Menu.md) | User selected wheel shortcuts and per-control placement for mod authors |
| [Configuration](Configuration.md) | Every host configuration option and its default |
| [Enabling mods](Enabling-Mods.md) | Turning mods off and on from the mod list |
| [Troubleshooting](Troubleshooting.md) | Practical checks for loading, input, persistence, and integration |
| [Callback timeouts](Callback-Timeouts.md) | Callback time limits, recovery, and fault behavior |

## Mod author guide

| Page | What it covers |
| --- | --- |
| [Quickstart](Quickstart.md) | Connecting, registering, exposing a setting, and saving |
| [BSX Lua](BSX-Lua.md) | Shared services, Safe tier settings, script interoperability, input coordination, and optional Native FFI |
| [Examples](Examples.md) | Working settings, persistence, overlays, editors, dialogs, and font examples |
| [Safety](Safety.md) | Unsafe integration patterns, consequences, and safer alternatives |
| [Registration](Registration.md) | Mod identity, metadata, callbacks, and lifetime |
| [Settings](Settings.md) | Tabs, sections, item definitions, values, and persistence |
| [External INI workflow](External-INI.md) | Complete working state, native Discard, worker persistence and cleanup |
| [Host persistence](Host-Persistence.md) | Optional saving by the host, stored files, and reading values at startup |
| [Controls](Controls.md) | All 24 control types and their constraints |
| [Actions and layout](Actions-and-Layout.md) | Page shortcuts, leading row icons, wide action rows, and descriptions |
| [Toasts](Toasts.md) | Mod initiated notifications, styles, timing and cleanup |
| [Charts](Charts.md) | Line, area and bar charts on settings rows with streamed samples |
| [Tooltips](Tooltips.md) | Short hover and focus hints on setting rows, limits, and languages |
| [Bindings](Bindings.md) | Keyboard and gamepad values, capture, and filtering |
| [Hotkey listeners](Hotkeys.md) | Automatic keyboard and controller callbacks, live rebinding, and cleanup |
| [Enabling mods](Enabling-Mods.md) | The player's enable switch, state queries, and change notification |
| [Updates](Updates.md) | Refresh scopes, content replacement, and visibility |
| [Pages](Pages.md) | Custom pages, custom rows, input events, and visible items |
| [Overlays](Overlays.md) | Layer registration, ordering, drawing, and display context |
| [Text](Text.md) | Text drawing, interactive editors, styling, and edit results |
| [Dialogs](Dialogs.md) | Confirmation requests, hold durations, and result callbacks |
| [Audio](Audio.md) | Native menu sounds, volume, playback operations and lifetime |
| [Fonts](Fonts.md) | Font selection and game font operations |
| [Localization](Localization.md) | Supported language codes and localized content |
| [Cpp](Cpp.md) | C++ client objects, setting helpers, and ownership |
| [Reference](Reference.md) | Complete v1 operation index and exported entry points |
| [Versions](Versions.md) | Product version, API negotiation, and compatibility |

## Integration model

A mod registers its identity and callbacks. The menu requests the mod's name, tabs, and settings when the player needs them. Setting changes reach the mod through callbacks, and saving provides a snapshot for the mod to persist. Custom drawing uses the render context supplied by the menu.

Each mod owns its gameplay behavior and configuration. Crimson Mod Menu supplies presentation, interaction, and the API that connects them.
