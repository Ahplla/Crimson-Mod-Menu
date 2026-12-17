# Using the Menu

## Open and navigate

F5 toggles the menu by default. The default controller combination is LB + View. Both shortcuts can be changed in the menu's settings or through [Configuration](Configuration.md).

Crimson Mod Menu stays at the top of the mod list. Matching search results also place it first. The localized Mod Page action opens the selected mod's external page.

The bottom prompts describe the actions available in the current view. Text fields, file dialogs, binding capture, and custom pages give their own actions priority while active.

| Action | Keyboard | Xbox style controller |
| --- | --- | --- |
| Open or close | F5 | LB + View |
| Move between rows | Up and Down | Direction pad or left stick |
| Adjust a value | Left and Right | Left and Right |
| Activate a row | F or Enter | X |
| Return | Esc | B |
| Previous tab | Q, Z, or Page Up | LB |
| Next tab | E, C, or Page Down | RB |
| Apply and save settings | Hold Space | Hold A or Start |
| Restore current page defaults | R | Y |
| Enable or disable the focused mod, in the mod list | R | Y |
| Search | V or Ctrl+F | Follow the search prompt |
| Mod Page, when available | H | Left stick click |

Mouse users can select rows, click controls, drag sliders, and scroll lists. The active device determines the navigation prompts. PlayStation icon styling is available in the menu configuration.

## Radial quick menu

Hold F6, or RB + View on a controller, while the menu is closed to open the radial quick menu. Use Add to open the normal mod menu and choose a mod or one supported control for the wheel. Point at an added mod and release to open its quick controls. [Radial quick menu](Radial-Menu.md) describes the controls and saving behavior.

## Change settings

Select a mod, choose a tab, and navigate its sections. A collapsible section expands or folds when activated. Hidden settings stay outside the displayed list, while settings marked read_only remain informational.

Controls cover switches, numbers, option lists, text, colors, bindings, files, fonts, and specialized displays. [Controls](Controls.md) describes the complete catalog for mod authors.

## Save and restore

With AutoSave set to false, changes can be applied during the session before the player explicitly saves. Leaving a changed mod can present Save, Discard, and Cancel choices. Save asks the mod to persist its settings. Discard clears the menu's edited view so the mod can provide its values again. Cancel keeps the current view open.

The participating mod determines how live gameplay changes and stored settings relate. For example, a visual change may appear immediately and become persistent after Save. A mod that maintains a working configuration can also return that working state when its settings are requested again.

Restore defaults applies to the current settings page. Save afterward to persist the restored configuration. Enabling AutoSave requests saving as settings change.

Some settings take effect after restarting the game. When a mod marks these settings, saving a changed value displays a Restart Required notice naming the mod. Choose Close to dismiss it, then restart the game to apply the saved changes.

## Search

Use V or Ctrl+F where the search action is available. Enter the setting or mod name you want to locate, then navigate the matching results. The current search prompt offers a clear action to restore the full list.

For dropdowns with more than 256 choices, activate the row with F, Enter, X on a controller or a click. The picker opens at the current choice. Left and Right on the setting row still cycle through options.

1. Click the search box, press V or click the right stick. Type part of a name to narrow the results. English letters match regardless of case. Other characters match exactly.
2. Press Enter to finish typing or click a result. The number beside each result shows its position in the full list, starting at 1. Delete or Y clears the filter.
3. Highlight the choice and hold Select (Space or A) to apply it. Esc or B backs out of the editor or picker. The mod's usual save settings still apply.

## Capture a binding

Activate a keyboard or gamepad binding and press the desired input or combination. Keyboard bindings accept the categories permitted by the mod. Gamepad bindings use controller inputs. Esc cancels capture; Delete or Backspace clears the binding.

## Edit text

Activate a text field to begin editing. Standard selection, clipboard, undo, and redo actions are available. Enter confirms a single line field. Ctrl+Enter confirms a multiline field. Esc first resolves the active input method composition, then cancels the edit, then returns from the view as appropriate.

The virtual keyboard supports gamepad entry and installed Windows input methods. ForceVirtualKeyboard can also show it while using the mouse. Within the virtual keyboard, A activates a key, X performs backspace, Y changes letter case, and Start confirms composition followed by the field. LB and RB switch candidate pages or symbol pages according to context.

## Choose files and fonts

A file control opens the appropriate file, folder, or save dialog. File filters and the initial directory come from the mod. Save dialogs can request confirmation before an existing destination is selected for replacement. The mod performs the actual file operation.

A font control offers Auto, system font families, and Game when the mod enables that choice. The mod applies the selected font to its own content.

## Manage overlays

The menu's overlay settings list registered layers. Change their enabled state and order there. A layer can remain visible during gameplay, and the menu appears above mod layers when opened.

## Read performance diagnostics

The host's Diagnostics tab measures the game frame pacing and the drawing cost of every enabled mod layer. Record performance diagnostics under General switches sampling on and off, sits beside the aggregation period slider, and is on by default. The Diagnostics tab appears before About while the switch is on and disappears when it is turned off. While diagnostics are off the frame path samples nothing at all.

The first two rows each contain four independent plots. Each plot has its own title, latest reading and vertical limits. A panel shows No data when it has no usable samples. Both rows refresh once per second while Diagnostics is visible.

| Row | Left to right | Vertical scale |
| --- | --- | --- |
| Memory | RAM, VRAM, Game RAM, Game VRAM | Each panel fits its own recent readings in GiB. The limits include padding and move in steps of at least 0.1 GiB. |
| Utilisation | CPU, GPU, Game CPU, Game GPU | Each panel spans 0% to 100%. Game CPU is measured against the whole machine. |

For example, RAM may span 27.0 to 29.5 GiB while Game RAM spans 11.0 to 13.0 GiB. Compare the numbers at the right edge before comparing the height of two peaks. The [chart API](Charts.md) offers the same layout to mods.

The frame-rate chart plots the average frame rate of each sampling window, and the frame-time chart plots two series side by side: the average frame time and the worst frame time of the same window, so a stutter never hides behind an average. Both charts keep filling while the menu is closed, so opening the menu shows what just happened instead of a single reading.

Every overlay layer gets its own cost chart, one row per layer, labelled with the mod and layer identifiers. The section opens with the host's own cost under the name Crimson Mod Menu (host), because the menu, the radial menu, Toasts and independent dialogs are drawn by the host rather than by a registered layer. The curve is the callback time in milliseconds, which makes a layer responsible for frame-time spikes visible at a glance. With no overlay layers registered the section shows the host row plus a single line explaining the state.

A compact performance overlay switch follows the cost charts. While it is on, a small readout sits in one screen corner and keeps updating after the menu closes. The corner (top left, top right, bottom left, bottom right), the opacity and the colour of its backdrop are the only settings, and the readout stays above every mod layer, the menu, the radial menu, Toasts and dialogs. The text reports the frame rate with its minimum and maximum, the frame time with the window average and the worst frame, the total overlay cost with the mod share, the host cost with its 95th percentile under the full product name, the three slowest mod layers with their 95th percentile each, machine and game CPU and GPU shares, machine RAM and VRAM as used & total, and the game process's own RAM and VRAM. The panel uses the game font for the current language and falls back to an installed system font when a game font is unavailable. The white line below the text shows the latest 120 frame rate readings. It starts after two readings and fills about 30 seconds at four updates per second. Its scale follows recent frame rates. Turning off the compact overlay hides the readout and the line. Keep the same renderer, resolution and HDR settings when comparing two captures. The full width frame rate chart on the Diagnostics tab remains available.

The environment section lists one row per value that matters when reporting a problem: host and API version, game executable and file version, renderer path with back-buffer size, colour mode and reference white, presented frame index, display mode, graphics adapter, processor, Windows build, game language and Windows language side by side, and the mod and layer counts. These rows are plain text without a status dot. The configuration file, log file, and module inventory each get their own group under the environment rows, where the header names the file and the path is the only line inside, so a long path is never squeezed by a row title.

Aggregation period selects how often a summary is written to the host log, from 10 through 600 seconds. Each period writes the frame summary plus one memory and utilisation sample taken at that moment, and nothing is written while diagnostics are off. [Managed logging](Logging.md) describes the resulting lines, and [Configuration](Configuration.md) shows the matching INI keys.
