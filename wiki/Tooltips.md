# Tooltips

Mods can attach a short hint to an ordinary setting row. The menu shows it in a small panel after the player rests the pointer on the row, or after keyboard or gamepad focus rests on it. The tooltip operation belongs to the version 1 function table, so it extends API version 1 without changing the registration ABI. An older host without the operation shows the row without a tooltip.

## Tooltips & descriptions

The right side details panel already shows the selected row's full description, and hovering a row selects it. A tooltip is an additional short hint for the row itself, such as a unit, a side effect, a requirement or a shortcut. Keep tooltips to one or two short sentences and leave longer explanations in the description.

## Setting & clearing a tooltip

Mod::SetItemTooltip accepts a tab, an item and UTF 8 text. Pass nullptr or an empty string to clear a tooltip. Each mod can retain up to CRIMSON_ITEM_TOOLTIP_MAX_COUNT (4,096) tooltip identities. Clear the keys of removed entries when replacing a dynamic list.

| Parameter or result | Meaning |
| --- | --- |
| tab, item | Identity of the row; the item does not have to be loaded yet |
| utf8_text | Null terminated UTF 8 text of at most CRIMSON_ITEM_TOOLTIP_MAX_BYTES (1,024) bytes; null or empty clears |
| 1 | The tooltip was set, replaced or cleared; clearing a row without a tooltip also returns 1 |
| 0 | Invalid identifiers, an unregistered mod, text too long or invalid UTF 8, or per mod limit |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Attach a tooltip declaratively, or clear an item tooltip at runtime.
void AttachAndClearTooltip(crimson::App& app) {
    app.Tab("Travel", "Travel")
       .Section("Options", "Options")
       .Toggle("FastTravel", "Enable anywhere fast travel", false)
       .Tooltip("Takes effect after loading a save.");

    // Clear dynamically after Start if needed
    app.Mod().SetItemTooltip("Travel", "OldHint", nullptr);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void AttachAndClearTooltipLegacy(crimson::Mod& mod) {
    mod.SetItemTooltip("Travel", "FastTravel", "Takes effect after loading a save.");
    mod.SetItemTooltip("Travel", "OldHint", nullptr);
}
```

#### C API

```c
void AttachAndClearTooltipC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, set_item_tooltip)) return;
    api->set_item_tooltip("example.mod", "Travel", "FastTravel", "Takes effect after loading a save.");
    api->set_item_tooltip("example.mod", "Travel", "OldHint", NULL);
}
```

<!-- sdk-tabs:end -->

## Languages & dynamic updates

Tooltips are keyed by the row identity, not by language. They survive content refreshes and language changes, and are removed when the mod unregisters or replaces its registration. In the Latest C++ SDK, LocalizedTooltip updates the host tooltip automatically when the menu language changes. In legacy or C code, publish tooltips inside get_tab_content for the supplied lang_code so newly loaded rows immediately use the active language.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Register per-language tooltip overrides evaluated automatically for the active menu language.
void ConfigureLocalizedTooltip(crimson::App& app) {
    app.Tab("Travel", "Travel")
       .Section("Options", "Options")
       .Toggle("FastTravel", "Enable anywhere fast travel", false)
       .Tooltip("Takes effect after loading a save.")
       .LocalizedTooltip("ger", "Gilt erst nach dem Laden eines Spielstands.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
int OnGetTabContentLegacy(crimson::Mod& mod, const char* tab, const char* lang, CrimsonModTabContent* out) {
    const bool german = lang && std::strcmp(lang, "ger") == 0;
    mod.SetItemTooltip(
        tab, "FastTravel",
        german ? "Gilt erst nach dem Laden eines Spielstands." : "Takes effect after loading a save.");
    (void)out;
    return 1;
}
```

#### C API

```c
void PublishLocalizedTooltipC(const CrimsonModMenuApiV1* api, const char* tab, const char* lang) {
    if (!api || !CRIMSON_API_HAS(*api, set_item_tooltip)) return;
    const char* text = (lang && strcmp(lang, "ger") == 0)
        ? "Gilt erst nach dem Laden eines Spielstands."
        : "Takes effect after loading a save.";
    api->set_item_tooltip("example.mod", tab, "FastTravel", text);
}
```

<!-- sdk-tabs:end -->

## Display behavior

| Input | Behavior |
| --- | --- |
| Mouse | The pointer rests on the row for 500 ms; the panel appears below and to the right of the cursor |
| Keyboard or gamepad | Focus rests on the row for 500 ms; the panel appears below the row's title, or above when needed |

The panel fades in over 150 ms, wraps at 420 design pixels, and closes immediately on scroll, click, wheel input, key press, focus change, or closing the menu. Section headings and generated child rows of colors and multi-selection groups never show the parent's tooltip.
