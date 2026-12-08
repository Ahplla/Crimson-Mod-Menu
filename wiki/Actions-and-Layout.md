# Actions and layout

Mods can put frequently used page actions in the bottom keyguide bar, give tabs custom save flows, attach icons to ordinary rows, and display standalone buttons as wide rows with a description underneath. These operations share CrimsonModMenuApiV1 with every other feature.

## Page actions

set_tab_actions accepts mod_id, tab_key, actions, and count. Register the mod first. Each call replaces the tab's complete action list, up to four actions, and count zero clears it.

| CrimsonTabAction field | Meaning |
| --- | --- |
| key | Stable action identity, delivered as item_key to on_button_clicked |
| label | Localized short action label, up to 256 UTF 8 bytes |
| keyboard_vk | One Windows virtual key code, or zero to omit the keyboard binding |
| gamepad_button | One XInput digital button bit, or zero to omit the gamepad binding |
| enabled | Zero hides and disables the action; nonzero enables it |

Each entry needs at least one unique binding. Directional arrows, W, A, S, D, gamepad directions, and F5 are reserved. A custom Back action must bind both Escape and gamepad B together. Registering an enabled action on Space, gamepad A, or gamepad Start transfers saving ownership for that tab from the menu to your mod.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Attach custom keyguide actions (up to 4) directly on a TabBuilder.
void AddTabBarActions(crimson::App& app) {
    app.Tab("Locations", "Locations")
       .Action("RefreshList", "Refresh", VK_F6, XINPUT_GAMEPAD_X, [&app]() {
           app.Refresh("Locations");
       })
       .Action("DeleteLoc", "Delete", VK_DELETE, XINPUT_GAMEPAD_Y, [&app]() {
           app.Toast("Deleted selection.");
       });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void AddTabBarActionsLegacy(const crimson::Mod& mod) {
    const CrimsonTabAction actions[] = {
        { "RefreshList", "Refresh", VK_F6, XINPUT_GAMEPAD_X, 1 },
        { "DeleteLoc", "Delete", VK_DELETE, XINPUT_GAMEPAD_Y, 1 },
    };
    mod.SetTabActions("Locations", actions, 2);
}
```

#### C API

```c
void AddTabBarActionsC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, set_tab_actions)) return;
    const CrimsonTabAction actions[] = {
        { "RefreshList", "Refresh", VK_F6, XINPUT_GAMEPAD_X, 1 },
        { "DeleteLoc", "Delete", VK_DELETE, XINPUT_GAMEPAD_Y, 1 },
    };
    api->set_tab_actions("example_mod", "Locations", actions, 2);
}
```

<!-- sdk-tabs:end -->

## Tabs managed by the mod

set_tab_managed declares that the mod owns a tab's editing, persistence, and confirmation flow. Values still reach change callbacks normally, while host auto-save, unsaved markers, default Save or Reset guides, host export, and Discard skip the tab. Use this for search filters, browsers, or custom editors.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Mark a live search or browser tab as managed by the mod so host Save/Discard skip it.
void ConfigureBrowserTab(crimson::App& app, crimson::Setting<std::string>& searchQuery) {
    app.Tab("Browser", "Preset Browser")
       .Managed(true)
       .Section("Search", "Search")
       .Text("Query", "Filter presets", searchQuery, 64);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void ConfigureBrowserTabLegacy(crimson::Mod& mod) {
    mod.SetTabManaged("Browser", true);
}
```

#### C API

```c
void ConfigureBrowserTabC(const CrimsonModMenuApiV1* api) {
    if (api && CRIMSON_API_HAS(*api, set_tab_managed)) {
        api->set_tab_managed("example_mod", "Browser", 1);
    }
}
```

<!-- sdk-tabs:end -->

## Wide action rows & descriptions

set_item_presentation changes how a setting row lays out its title, action area, and description.

| Flag | Value | Result |
| --- | --- | --- |
| CRIMSON_PRESENTATION_DEFAULT | 0 | Removes the presentation override |
| CRIMSON_PRESENTATION_ACTION_ROW | 1 | A BUTTON uses the full row width with no separate right side button |
| CRIMSON_PRESENTATION_DESCRIPTION_BELOW | 2 | Displays the item's description beneath its title |

Combine flags 1 and 2 for directory or list entries carrying a name plus context underneath.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Render a button as a full-width list entry with wrapped subtitle underneath.
void AddWideLocationEntry(crimson::App::SectionBuilder& sec) {
    sec.Button("Loc0", "Harbor Overlook", "Teleport", [] { /* teleport */ })
       .Description("Region: Coastline   Distance: 420 m")
       .Presentation(CRIMSON_PRESENTATION_ACTION_ROW | CRIMSON_PRESENTATION_DESCRIPTION_BELOW);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void ApplyWideRowStyleLegacy(const crimson::Mod& mod) {
    mod.SetItemPresentation(
        "Locations", "Loc0",
        CRIMSON_PRESENTATION_ACTION_ROW | CRIMSON_PRESENTATION_DESCRIPTION_BELOW);
}
```

#### C API

```c
void ApplyWideRowStyleC(const CrimsonModMenuApiV1* api) {
    if (api && CRIMSON_API_HAS(*api, set_item_presentation)) {
        api->set_item_presentation(
            "example_mod", "Locations", "Loc0",
            CRIMSON_PRESENTATION_ACTION_ROW | CRIMSON_PRESENTATION_DESCRIPTION_BELOW);
    }
}
```

<!-- sdk-tabs:end -->

## Leading row icons

set_item_icon attaches an RGBA8 icon (1 through 256 pixels per side) to an ordinary row by mod_id, tab_key, and item_key. Pass a null descriptor to clear it. Each mod may retain up to 4,096 icon identities and 32 MiB of decoded pixel storage.

| CrimsonItemIcon field | Required value |
| --- | --- |
| struct_size | sizeof(CrimsonItemIcon) |
| width, height | Each dimension is between 1 and 256 pixels |
| stride_bytes | At least width × 4 bytes per row |
| pixels_rgba8 | Top to bottom RGBA8 pixels with straight alpha |
| byte_count | Readable buffer size, at least (height − 1) × stride_bytes + width × 4 |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Attach an RGBA8 icon inline; empty vector clears any prior icon on Start.
void AddIconRow(crimson::App::SectionBuilder& sec, std::vector<uint8_t> rgba, uint32_t w, uint32_t h) {
    sec.Button("Loc0", "Harbor Overlook", "Open", [] {})
       .Icon(w, h, std::move(rgba));
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void AttachRowIconLegacy(const crimson::Mod& mod, const uint8_t* rgba, uint32_t w, uint32_t h) {
    CrimsonItemIcon icon{};
    icon.struct_size = sizeof(icon);
    icon.width = w;
    icon.height = h;
    icon.stride_bytes = w * 4u;
    icon.pixels_rgba8 = rgba;
    icon.byte_count = static_cast<uint64_t>(w) * h * 4u;
    mod.SetItemIcon("Locations", "Loc0", &icon);
}
```

#### C API

```c
void AttachRowIconC(const CrimsonModMenuApiV1* api, const uint8_t* rgba, uint32_t w, uint32_t h) {
    if (!api || !CRIMSON_API_HAS(*api, set_item_icon)) return;
    CrimsonItemIcon icon = { sizeof(icon), w, h, w * 4u, rgba, (uint64_t)w * h * 4u };
    api->set_item_icon("example_mod", "Locations", "Loc0", &icon);
}
```

<!-- sdk-tabs:end -->

## Integration responsibilities

Keep callbacks short, queue file or network work to background workers, use stable item keys across languages, and clear obsolete dynamic icon or presentation keys when regenerating lists.
