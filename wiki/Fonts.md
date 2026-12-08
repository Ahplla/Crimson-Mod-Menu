# Font Selection and Game Fonts

The font picker communicates a selection to the mod. The mod applies that selection to its own drawing or text formats.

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

## Host text drawing & fallback policy

CrimsonDrawTextParams.custom_font_family accepts a wide family name, where null follows the game font. While game font preparation runs in the background, copy_game_font and host text drawing return 0 so mods retry cleanly on the next render frame. When an explicit family omits glyphs, the host cascades across game fonts and Windows system fallbacks before drawing missing glyph boxes.

## Tracking game font changes

copy_game_font returns the active game family name and an owned AddRef IDWriteFontCollection reference. game_font_revision increments whenever font loading or language changes affect the loaded game font. crimson::OwnedFont tracks revision changes automatically and releases the previous COM reference safely on destruction or replacement.

| Parameter | Meaning |
| --- | --- |
| family | Writable wchar_t array |
| family_capacity | Array capacity in wchar_t elements, including terminator |
| collection | Address of a void* receiving an AddRef IDWriteFontCollection |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// OwnedFont polls GameFontRevision, re-copies only on change, and releases COM references on destruction.
void SyncGameFont(crimson::App& app, crimson::OwnedFont& cachedFont) {
    if (cachedFont.Refresh(app.Client())) {
        const std::wstring& family = cachedFont.Family();
        void* collection = cachedFont.RawCollection();
        (void)family;
        (void)collection;
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// Track revision manually and release the previous AddRef IDWriteFontCollection before replacing.
void SyncGameFontLegacy(crimson::Client& client, uint64_t& lastRevision, IUnknown*& ownedCollection) {
    const auto& api = client.Api();
    if (!CRIMSON_API_HAS(api, copy_game_font)) return;
    const uint64_t rev = client.GameFontRevision();
    if (ownedCollection && rev != 0 && rev == lastRevision) return;

    wchar_t family[256] = {};
    void* raw = nullptr;
    if (api.copy_game_font(family, 256, &raw) && raw) {
        if (ownedCollection) ownedCollection->Release();
        ownedCollection = static_cast<IUnknown*>(raw);
        lastRevision = rev;
    }
}
```

#### C API

```c
// Copy the active game font collection in C and release its COM reference when finished.
void CopyAndReleaseFontC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, copy_game_font)) return;
    uint64_t rev = CRIMSON_API_HAS(*api, game_font_revision) ? api->game_font_revision() : 0;
    wchar_t family[256] = {0};
    void* raw_collection = NULL;
    if (api->copy_game_font(family, 256, &raw_collection) && raw_collection) {
        ((IUnknown*)raw_collection)->lpVtbl->Release((IUnknown*)raw_collection);
    }
    (void)rev;
}
```

<!-- sdk-tabs:end -->

## Borrowed & owned collections

font_collection in CrimsonOverlayRenderContext is borrowed for that callback only. The collection returned by copy_game_font is owned through its added reference. Apply the matching lifetime rule when creating DirectWrite text formats.
