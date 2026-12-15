# Localization checks

## Before migration

Read wiki/Localization.md from the target CMM revision. Cross-check crimson::language::Languages in include/crimson_mod_menu.hpp or kGameLangs in older src/bridge/cmm_i18n.cpp revisions. Resolve discrepancies against the target build. CMM 1.6.0 uses:

    eng zho-cn zho-tw kor jpn ger fre spa-es spa-mx por-br rus ita pol tur ara

Auto is a host preference. Use the resolved lang_code supplied to each content callback. Map legacy locales explicitly at import, for example pt-BR to por-br, de/deu to ger, fr/fra to fre and zh-TW to zho-tw. Keep both Spanish regions and Chinese scripts distinct. Resolve ambiguous source labels from their content or project documentation. Preserve extra source locales separately if the host cannot request them.

Build an independent expected map from original resources before removal. Account for every translated field, including mod info, homepage, tabs, sections, titles, descriptions, tooltips, buttons, hotkeys and ordered option labels. Document missing translations and intentional identical strings per field. Use a documented fallback for uncovered fields only. Do not invent translations to pass checks.

## Implementation

Use canonical keys for registration even if the host accepts aliases. Check the target C++ header for alias handling. In headers with crimson::language::Languages, nonempty canonical fields take priority over aliases. Rebuild consumers to pick up header changes. Custom C callbacks still own their translation lookup. For separate overlays only, capability-check copy_active_language and keep the last successful result on failure. Avoid cached startup language in callbacks. Include language in cache keys and refresh on changes.

Keep IDs, setting types, defaults, current values and option indices stable. Store UTF-8 strings and pointer arrays through response consumption. Check for ItemBuilder::LocalizedOptions in the actual header. For Dropdown, EnumButton and MultiSelect, chain .LocalizedOptions("por-br", {"Azul", "Verde"}) on a two-option control with the corresponding order. Incomplete lists are ignored. The original 1.6.0 header only localized the title and description through .Localized(). For older headers or C callbacks supply per-language constraints.options through get_tab_content. Return the same option semantics at each index.

## Verify the mod

Use a test host to capture the actual registered callbacks with a fixed configuration. Copy returned fields immediately. Query every code, then an unknown code, then every code again in the same session. Also exercise direct switches between regional variants and return to the initial language. Repeat with a changed selection. Check localized tooltips and live progress or status updates after switching languages. Check Save, Discard, Reset and restart in game. Record the requested code, field ID and expected versus returned text for failures. Separate callback results from rendered UI observations.

Run Python 3.9+ from the skill root:

    python scripts/Verify-Localization.py path/to/wiki/Localization.md expected.json observed.json

Use UTF-8 JSON. Expected is an object keyed by every canonical language plus "unsupported" for the unknown query. Each value is a flat map of stable field paths to strings, numbers, booleans or ordered arrays. Include stable IDs in paths and include option IDs, labels and selection indices. For example one field map could be:

    {"General.title":"Geral","General.Color.labels":["Azul","Verde"],"General.Color.index":1}

Observed is an ordered array of pairs such as ["por-br",{"General.title":"Geral"}] using the full field maps. Include all expected fields on every query. Extra switches are allowed. Use the same configuration for expected and observed. Keep exceptions explicit in expected. Never generate expected from the migrated callbacks. For SDK distributions without wiki use the matching repository wiki.

Validate-Integration.ps1 tests the supplied template with a synthetic host. It cannot certify a migrated mod. If actual captures or gameplay checks are unavailable, report them as pending.
