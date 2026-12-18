# Crimson Mod Menu C++ Starter Mod

This example builds `starter_mod.asi` using only the header-only C++ SDK (`include/crimson_mod_menu.hpp`).

- Public SDK headers on GitHub (`include/`): https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include
- Starter mod folder on GitHub (`examples/cpp/starter_mod/`): https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/examples/cpp/starter_mod

To use the SDK in an external mod project, copy all five headers from `include/` (`crimson_mod_menu.hpp`, `crimson_mod_menu_api.h`, `crimson_mod_menu_api_query.h`, `crimson_mod_menu_enable_api.h`, `crimson_mod_menu_version.h`) into your project's include folder and `#include "crimson_mod_menu.hpp"`.

It demonstrates how `crimson::App` handles connection, host-managed logging, automatic persistence restore, localization, bound atomic settings, hotkeys, dialogs, toasts, and managed hooks without manual C callback plumbing. It also shows current menu features: a radial-wheel ON/OFF toggle kept in sync via `UpdateRadialToggle` (required when state changes outside menu input, e.g. the quick-toggle hotkey, because `SetBool` does not fire `on_change`), and a color setting bound to `Setting<CrimsonColorRGBA>` (colors stay in sRGB; under HDR10 the host composites the menu in linear space).
