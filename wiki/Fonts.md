# Font Selection and Game Fonts

The font picker communicates a selection to the mod. The mod applies that selection to its own drawing or text formats.

The host builds the installed font list and preview asynchronously. Select a font from the list to preview its glyphs. The preview can take a moment to appear after changing families or display scale. The built-in performance panel follows the current game language font and uses an installed font when the game font is unavailable.

## Font picker control

| Value | Meaning |
| --- | --- |
| Auto | Use the mod's automatic font policy |
| Game | Use the game's current language font |
| A system family name | Use that installed family, such as Segoe UI |

Expose CRIMSON_CONTROL_FONT with a STRING value. Add Game to constraints.options when the mod supports game fonts. Keep stored family names within 255 UTF 8 bytes.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Expose a font picker bound safely to a Setting<std::string>.
crimson::Setting<std::string> g_hudFont{"Auto"};

void AddFontSetting(crimson::App& app) {
    app.Tab("Style", "Style")
       .Section("Fonts", "Typography")
       .Font("HudFont", "HUD Font", g_hudFont, true)
       .Description("Choose Auto, Game, or an installed system font family.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static const char* const kFontExtras[] = { "Game" };

CrimsonModSettingItem MakeFontSettingLegacy() {
    auto item = crimson::Item(CRIMSON_CONTROL_FONT, "HudFont", "HUD Font", crimson::Value("Auto"));
    item.constraints.options = kFontExtras;
    item.constraints.option_count = 1;
    return item;
}
```

#### C API

```c
static const char* const kFontExtrasC[] = { "Game" };

CrimsonModSettingItem MakeFontSettingC(const char* current_font) {
    CrimsonModSettingItem item = {0};
    item.key = "HudFont";
    item.title = "HUD Font";
    item.control_type = CRIMSON_CONTROL_FONT;
    item.default_value.type = CRIMSON_VALUE_STRING;
    item.default_value.str_val = "Auto";
    item.current_value.type = CRIMSON_VALUE_STRING;
    item.current_value.str_val = current_font ? current_font : "Auto";
    item.constraints.options = kFontExtrasC;
    item.constraints.option_count = 1;
    return item;
}
```

<!-- sdk-tabs:end -->

## Host text, font changes and fallback

Leave custom_font_family null to follow the active game font policy. Pass a wide family name for an explicit selection. Font selection settings keep their existing values. When an explicit family omits glyphs, the host cascades across game fonts and Windows system fallbacks before drawing missing glyph boxes. When no game or language font can be loaded at all, for example on a Wine prefix that has neither the requested UI family nor Segoe UI, the host builds the stack from installed fallback fonts so mixed-script text still renders: a Latin face (Arial, then Tahoma) and a CJK face (MS Gothic, Microsoft YaHei, or SimSun), opening the system default font if even those are missing.

Call get_font_info with a zero initialized CrimsonFontInfo whose struct_size equals sizeof(CrimsonFontInfo). Success returns 1 and supplies a copied family name and revision. It returns 0 for a null pointer, a struct_size below sizeof(CrimsonFontInfo), a game family that is not available yet, or a revision that changed during the read. While game font preparation runs in the background the family is not available, so a mod retries cleanly on the next render frame and keeps the family it already had.

| CrimsonFontInfo field | Meaning |
| --- | --- |
| struct_size | sizeof(CrimsonFontInfo) on entry |
| revision | Increments whenever font loading or language changes affect the loaded game font |
| family | Copied game family name in a writable wchar_t array of 256 elements |

Refresh cached text when revision changes. The caller owns the result and has no font object to release. Glyph rasterization is cached under a stable per-face cache identity rather than a font object pointer, so recreating a font object does not invalidate cached glyphs, and a retained text layout stays bound to the font faces that shaped it, so its glyph indices keep resolving against the original faces even when the active font stack changes.



The samples below show the same read for each SDK revision. The third one is the only form that talks to the table directly.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Client::FontInfo fills a CrimsonFontInfo; re-copy only when the revision changes.
bool SyncGameFont(crimson::App& app, CrimsonFontInfo& cached) {
    CrimsonFontInfo next{};
    if (!app.Client().FontInfo(next)) return false;
    if (cached.revision != next.revision) cached = next;
    return true;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// The legacy client reads the same current font information member from the API v1 table.
bool SyncGameFontLegacy(const crimson::Client& client, CrimsonFontInfo& cached) {
    const auto& api = client.Api();
    CrimsonFontInfo next{};
    next.struct_size = sizeof(next);
    if (!CRIMSON_API_HAS(api, get_font_info) || !api.get_font_info(&next)) return false;
    if (cached.revision != next.revision) cached = next;
    return true;
}
```

#### C API

```c
int ReadFontC(const CrimsonModMenuApiV1* api, CrimsonFontInfo* out_info) {
    CrimsonFontInfo next = {0};
    if (!api || !out_info || !CRIMSON_API_HAS(*api, get_font_info)) return 0;
    next.struct_size = sizeof(CrimsonFontInfo);
    if (!api->get_font_info(&next)) return 0;
    *out_info = next;
    return 1;
}
```

<!-- sdk-tabs:end -->

## Font information lifetime

Use get_font_info to obtain a copied game font family name and revision. Keep the copied name in mod owned storage. The retired copy_game_font and game_font_revision slots remain callable only for binary compatibility and return failure on current hosts. Previously compiled calls receive a rate limited diagnostic. Recompiling source that uses retired calls produces a deprecation warning. The render context legacy font fields remain null; no DirectWrite factory, collection, or target is exposed.

For the current game font policy, see [Text](Text.md#text-drawing) and [Drawing API](Drawing-API.md#drawing-text).

## Measuring text

Client::MeasureText queries the host's layout without a draw callback. Initialize CrimsonTextMetrics::struct_size and pass exactly one UTF-8 or wide string. Optional styling selects the same font policy as the draw command, including the no_wrap flag: measurement and drawing always use the same wrapping mode, so a no-wrap measure reports the single-line width even when it exceeds max_width. Width and height limits of zero or less leave the corresponding axis unconstrained. The result reports the width, height and line count. Check the return value before reading the result.

See [Drawing API](Drawing-API.md#drawing-text) for the three versioned MeasureText examples.

An older host can omit measure_text. Use a fallback layout such as a fixed width panel. Font metadata remains available through get_font_info on hosts supporting that operation.
