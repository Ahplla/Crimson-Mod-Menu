# Migration & External INI Guide

Use [OPTION_MAP.md](../assets/OPTION_MAP.md) to inventory every setting, hotkey, default, range, and gameplay application point before writing integration code. Give actions one callback and hotkeys one event producer, and preserve existing standalone fallback behavior.

Before removing metadata or converting JSON, capture the original translations and option order per [Localization checks](LOCALIZATION.md).

## Migrating from INIMETA or INI Master

1. Remove retired INIMETA or INI Master metadata, build steps, and obsolete assets from the active mod project.
2. Preserve Win32 version resources and existing INI paths, keys, defaults, and text encoding when users or external tools rely on them.
3. Decide between host managed persistence and a mod owned INI:
   1. Host managed persistence (recommended for new or ordinary mods): call EnableHostPersistence (or crimson::App::EnablePersistence) and read stored values before registering. When importing settings from a legacy INI, validate every imported value and keep the original INI as a backup for rollback.
   2. Mod owned INI (required when preserving external INI contracts): load and validate the entire INI before registering, maintain a single writer per key, and follow wiki/External-INI.md.

## Converting JSON Overrides to ASI

1. Identify which game data and behaviors the JSON overrides and map each entry to its runtime application and original state.
2. Verify equivalent runtime behavior before exposing controls in Crimson Mod Menu.
3. Migrate user provided values only when needed, define clear precedence between defaults and overrides, keep the original file available for rollback, and retire overlapping JSON overrides once the ASI takes ownership.

## Mod Owned INI Implementation Rules

1. [IniToggle.hpp](../assets/IniToggle.hpp) demonstrates registration, localized tabs and controls, input validation, reset handling, and by value save requests for a mod owned Boolean option. Pair it with [Connection.hpp](../assets/Connection.hpp) when negotiating the C ABI manually.
2. In on_save_config, immediately copy borrowed CrimsonModConfigEntry strings and values into owned storage before returning, merge partial tab saves into the complete mod state, and dispatch disk writes to a background worker (preserving unmapped keys, comments, and encoding).
3. Install set_discard_callback after registration (when available via CRIMSON_API_HAS) to restore affected working values from the last successful save snapshot on Discard. If rollback is required and the target host lacks set_discard_callback, use a mod owned Apply & Discard flow or expose a read only view.
4. Handle reset_defaults(nullptr) across all tabs even if the user has not opened every tab yet.

## Verification Checklist

1. Check Edit, Apply, Save, Discard, Reset Defaults (single tab and global), and game restart persistence.
2. Test missing, malformed, or read only INI files, unmapped keys, locale switching with fallback, hotkey rebinding without double triggering, and mod enable & disable toggling.
3. Compare the migrated mod against the independent language baseline using [Verify-Localization.py](../scripts/Verify-Localization.py). Investigate missing or changed translations before declaring parity.
