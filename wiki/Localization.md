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

Auto is a configuration choice; content queries receive the resolved canonical language such as eng, zho-cn, or ger. Keep mod_id, tab keys, section keys, item keys, and option ordering stable across languages so persisted values retain their exact meaning.

## Localized mod info, tabs, & items

In the Latest C++ SDK, LocalizedInfo, LocalizedHomepage, TabBuilder::Localized, and ItemBuilder::Localized store per-language translations that are resolved automatically whenever the menu language switches. In legacy or C integrations, switch on lang_code inside get_mod_info, get_tabs, and get_tab_content using UTF-8 strings backed by stable storage.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Register per-language mod name, tab title, and item labels cleanly in crimson::App.
void ConfigureTranslations(crimson::App& app, crimson::Setting<bool>& enabled) {
    app.Description("Improves combat telegraph visibility.")
       .LocalizedInfo("ger", "Kampf-Anzeige", "Verbessert die Sichtbarkeit von Angriffssignalen.");

    auto tab = app.Tab("General", "General").Localized("ger", "Allgemein");
    tab.Section("Main", "Main")
       .Toggle("Enabled", "Enable indicator", enabled)
       .Description("Turns the telegraph indicator on or off.")
       .Localized("ger", "Anzeige aktivieren", "Schaltet die Anzeige ein oder aus.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
int GetTabsLocalizedLegacy(const char* lang, CrimsonModTabList* out, void*) {
    const bool de = lang && std::strcmp(lang, "ger") == 0;
    static thread_local CrimsonModTabDescriptor tab;
    tab.tab_key = "General";
    tab.tab_title = de ? "Allgemein" : "General";
    out->tabs = &tab;
    out->tab_count = 1;
    return 1;
}
```

#### C API

```c
int GetTabsLocalizedC(const char* lang, CrimsonModTabList* out, void* user) {
    const int de = lang && strcmp(lang, "ger") == 0;
    static CrimsonModTabDescriptor tab;
    (void)user;
    tab.tab_key = "General";
    tab.tab_title = de ? "Allgemein" : "General";
    out->tabs = &tab;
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
    return app.Client().ActiveLanguage("eng");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
std::string GetMenuLanguageLegacy(crimson::Client& client) {
    return client.ActiveLanguage("eng");
}
```

#### C API

```c
void CopyMenuLanguageC(const CrimsonModMenuApiV1* api, char* out_buf, uint32_t cap) {
    if (!api || !CRIMSON_API_HAS(*api, copy_active_language) || !api->copy_active_language(out_buf, cap)) {
        // Retain the previous valid language or default to eng
    }
}
```

<!-- sdk-tabs:end -->

## Encoding & fonts

Public const char* text fields use UTF-8. Wide drawing and font family fields use wchar_t text. Retain localized strings in stable storage until the host copies callback results. Mods retaining DirectWrite font state can watch game_font_revision and re-copy fonts after language changes. See [Fonts](Fonts.md).
