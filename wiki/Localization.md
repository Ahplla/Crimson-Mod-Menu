# Localization

The host passes lang_code to content query callbacks. Return titles, descriptions, options, homepage text, and button labels for that language while retaining the same keys.

## Language codes

| Code | Language |
| --- | --- |
| Auto | Follow the game's language, then the Windows language as fallback |
| eng | English |
| zho-cn | Simplified Chinese |
| zho-tw | Traditional Chinese |
| kor | Korean |
| jpn | Japanese |
| ger | German |
| fre | French |
| spa-es | Spanish, Spain |
| spa-mx | Spanish, Mexico |
| por-br | Portuguese, Brazil |
| rus | Russian |
| ita | Italian |
| pol | Polish |
| tur | Turkish |
| ara | Arabic |

Auto is a host preference. Callbacks receive the resolved canonical code. Keep mod IDs, tab, section and item keys, and option order stable across languages.

## Localized mod info, tabs, & items

Prefer the canonical codes above or the constants in crimson::language. The current C++ header shares the host's code aliases. For example, pt-BR maps to por-br, deu to ger, fra to fre, zh-CN to zho-cn and zh-TW to zho-tw. es-ES and es-MX select spa-es and spa-mx respectively. Matching ignores ASCII case, surrounding spaces and tabs, and treats underscores as hyphens. Native display names and Auto resolution belong to the host.

For each field, App checks the nonempty canonical translation first, then aliases in the order in crimson::language::Languages, then the original text. Registration order between an alias and a canonical key makes no difference. Unknown codes remain separate from eng. Rebuild mods that embed the previous C++ header to get this behavior.

LocalizedOptions supplies labels for Dropdown, EnumButton and MultiSelect. Pass one nonempty label per original option, in the same order. Invalid lists are ignored. Without a matching list the entire original list is used. The title, selection index, bit mask and saved values are independent of these labels. LocalizedTooltip follows the queried tab language on hosts with set_item_tooltip.

With older headers or custom C callbacks, handle lang_code in get_mod_info, get_homepage, get_tabs and get_tab_content. Supply the matching constraints.options array yourself and keep its strings and pointers valid until the host copies them.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Register per-language mod name, tab title, and item labels cleanly in crimson::App.
void ConfigureTranslations(crimson::App& app, crimson::Setting<bool>& enabled) {
    app.Description("Improves combat telegraph visibility.")
       .LocalizedInfo("ger", "Kampf-Anzeige", "Verbessert die Sichtbarkeit von Angriffssignalen.");

    auto tab = app.Tab("General", "General").Localized("ger", "Allgemein");
    auto main = tab.Section("Main", "Main").Localized("ger", "Hauptmenü");
    main.Toggle("Enabled", "Enable indicator", enabled)
       .Description("Turns the telegraph indicator on or off.")
       .Localized("ger", "Anzeige aktivieren", "Schaltet die Anzeige ein oder aus.");

    main.Dropdown("Color", "Color", 0, {"Blue", "Green"})
        .Localized(crimson::language::BrazilianPortuguese, "Cor")
        .LocalizedOptions(crimson::language::BrazilianPortuguese, {"Azul", "Verde"});
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
int GetTabsLocalizedLegacy(const char* lang, CrimsonModTabList* out, void*) {
    const bool de = lang && std::strcmp(lang, "ger") == 0;
    static const CrimsonModTabDescriptor tabs[] = {{"General", "General"}, {"General", "Allgemein"}};
    if (!out) return 0;
    out->tabs = &tabs[de ? 1 : 0];
    out->tab_count = 1;
    return 1;
}
```

#### C API

```c
int GetTabsLocalizedC(const char* lang, CrimsonModTabList* out, void* user) {
    const int de = lang && strcmp(lang, "ger") == 0;
    static const CrimsonModTabDescriptor tabs[] = {{"General", "General"}, {"General", "Allgemein"}};
    (void)user;
    if (!out) return 0;
    out->tabs = &tabs[de ? 1 : 0];
    out->tab_count = 1;
    return 1;
}
```

<!-- sdk-tabs:end -->

## Reading the current menu language

copy_active_language belongs to CrimsonModMenuApiV1 and copies the resolved active language into a caller buffer so standalone overlays or worker notifications can match menu language before the settings page is opened.

| Parameter or result | Meaning |
| --- | --- |
| code | Caller owned char buffer for the resolved language code |
| capacity | Buffer capacity in bytes, including terminator; 32 bytes covers all current codes |
| 1 | Success; code contains a null terminated canonical language code |
| 0 | Invalid buffer, insufficient capacity, or unavailable language |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Query the active menu language with a fallback string.
std::string GetMenuLanguage(crimson::App& app) {
    auto code = app.Client().ActiveLanguage();
    return code.empty() ? "eng" : code;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
std::string GetMenuLanguageLegacy(crimson::Client& client) {
    const auto& api = client.Api();
    char code[32]{};
    if (CRIMSON_API_HAS(api, copy_active_language) && api.copy_active_language(code, sizeof(code)))
        return code;
    return "eng";
}
```

#### C API

```c
int CopyMenuLanguageC(const CrimsonModMenuApiV1* api, char* out_buf, uint32_t cap) {
    return api && CRIMSON_API_HAS(*api, copy_active_language) && api->copy_active_language(out_buf, cap);
}
```

<!-- sdk-tabs:end -->

## Encoding & fonts

Public const char* text fields use UTF-8. Wide drawing and font family fields use wchar_t text. Retain localized strings in stable storage until the host copies callback results. Mods retaining DirectWrite font state can watch game_font_revision and re-copy fonts after language changes. See [Fonts](Fonts.md).
