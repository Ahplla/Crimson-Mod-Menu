# Integration Option Map

Record the mod version, approved baseline, target SDK revision, and precedence between existing config files, in memory working state, and pending edits before writing code.

| INI & JSON key | Tab & item ID | Control & value type | Default, range & units | Gameplay application | Persistence & fallback |
| --- | --- | --- | --- | --- | --- |
| [Section] Key | TabKey & ItemKey | Toggle, Slider, Enum, Keybind, etc. | Default, min, max, step, units | Immediate, on Save, or after restart | Host managed or mod owned path, validation, behavior without Crimson Mod Menu |

For action buttons without persisted values, record the single handler callback and permitted thread. For hotkeys, record key syntax, focus requirements, rebinding behavior, event ownership, and standalone fallback. For localization, record source locale, canonical CMM code, per-field baseline, explicit fallback, stable option IDs and index order per [Localization checks](../references/LOCALIZATION.md). For the mod enable switch, document how gameplay hooks pause or restore when disabled.
