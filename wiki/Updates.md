# Refresh and Runtime Updates

Use refresh when the mod wants the host to request content again. Use replacement operations when the mod already has complete updated descriptors ready to submit.

These operations return 1 when the request is accepted and 0 when its identifiers, scope, or data fail validation. An accepted refresh schedules later content queries when the relevant view is needed.

## refresh

The arguments are mod_id, tab_key, and a CrimsonRefreshScope value.

| Scope | Value | mod_id | tab_key | Effect |
| --- | --- | --- | --- | --- |
| CRIMSON_REFRESH_MOD_LIST | 0 | Null or empty | Null or empty | Refresh mod list metadata |
| CRIMSON_REFRESH_MOD | 1 | Registered identity | Null or empty | Refresh the mod's cached presentation |
| CRIMSON_REFRESH_TABS | 2 | Registered identity | Null or empty | Request the tab list again |
| CRIMSON_REFRESH_TAB | 3 | Registered identity | Target tab key | Request that tab's content again |

For example, after changing a display mode in mod state, refresh the affected tab so its next query provides the appropriate controls. After changing available profiles, refresh the tab list when the set of tabs changes.

The current tab is retained by its key when available tabs change. If the mod hides the current tab, the menu returns to its first available tab. Keep tab keys stable across localization and content changes.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Invalidate a single tab or the entire tab list so callbacks rebuild content.
void InvalidateMenuContent(crimson::App& app, bool tabsChanged) {
    app.Refresh(tabsChanged ? nullptr : "status");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void InvalidateMenuContentLegacy(crimson::Mod& mod, bool tabsChanged) {
    if (tabsChanged) {
        mod.RefreshTabs();
    } else {
        mod.Refresh("status");
    }
}
```

#### C API

```c
void InvalidateMenuContentC(const CrimsonModMenuApiV1* api, int tabs_changed) {
    if (!api || !api->refresh) return;
    if (tabs_changed) {
        api->refresh("com.example.telemetry", NULL, CRIMSON_REFRESH_TABS);
    } else {
        api->refresh("com.example.telemetry", "status", CRIMSON_REFRESH_TAB);
    }
}
```

<!-- sdk-tabs:end -->

## update_item

Arguments are mod_id, tab_key, item_key, and new_item, a pointer to CrimsonModSettingItem.

This operation replaces the entire matching item, including its title, description, type, values, constraints, and flags. Populate every field the new item should retain. A null or empty new_item.key uses item_key. Explicitly matching the two keys keeps identity predictable.

The target must exist in loaded content. A null or empty tab_key searches the mod's loaded tabs and updates the first matching item. Supplying a specific tab is preferable when keys repeat across tabs.

The host copies the descriptor data during the call. A value change submitted this way updates presentation; the mod should apply the corresponding change to its own state as part of the same workflow.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Update a live progress bar and status badge without rebuilding the entire tab.
void PushLiveStatus(crimson::App& app, float progress) {
    app.UpdateProgressBar("status", "scan_progress", progress, "Scanning...");
    app.UpdateStatusBadge("status", "worker_state", "Active", CRIMSON_STATUS_OK);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void PushLiveStatusLegacy(crimson::Mod& mod, float progress) {
    CrimsonModSettingItem bar{};
    bar.key = "scan_progress";
    bar.title = "Scan Progress";
    bar.control_type = CRIMSON_CONTROL_PROGRESS_BAR;
    bar.default_value = crimson::Value(0.0f);
    bar.current_value = crimson::Value(progress);
    bar.constraints.min_value = 0.0f;
    bar.constraints.max_value = 100.0f;
    bar.constraints.overlay_text = "Scanning...";
    bar.constraints.status_tone = CRIMSON_STATUS_OK;
    bar.read_only = 1;
    mod.UpdateItem("status", bar);
}
```

#### C API

```c
void PushLiveStatusC(const CrimsonModMenuApiV1* api, float progress) {
    if (!api || !api->update_item) return;
    CrimsonModSettingItem bar = {0};
    bar.key = "scan_progress";
    bar.title = "Scan Progress";
    bar.control_type = CRIMSON_CONTROL_PROGRESS_BAR;
    bar.default_value.type = CRIMSON_VALUE_FLOAT;
    bar.default_value.float_val = 0.0f;
    bar.current_value.type = CRIMSON_VALUE_FLOAT;
    bar.current_value.float_val = progress;
    bar.constraints.min_value = 0.0f;
    bar.constraints.max_value = 100.0f;
    bar.constraints.overlay_text = "Scanning...";
    bar.constraints.status_tone = CRIMSON_STATUS_OK;
    bar.read_only = 1;
    api->update_item("com.example.telemetry", "status", "scan_progress", &bar);
}
```

<!-- sdk-tabs:end -->

## update_tab_content

Arguments are mod_id, tab_key, and new_content, a pointer to CrimsonModTabContent. Both identifiers must be populated.

A populated descriptor replaces the complete content of an already known tab. A null new_content invalidates the tab's loaded content and causes a later query. Keep get_tab_content capable of returning the same intended state.

When the tab list has yet to expose the target tab, an accepted request leaves content acquisition to the normal query flow. Keep the authoritative content in mod state so the next query supplies it.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// With crimson::App, update dynamic tables directly or refresh after mutating state.
void ReplaceStatusTable(crimson::App& app) {
    app.UpdateTable(
        "status",
        "metrics_table",
        {"Metric", "Value"},
        {{"FPS", "120"}, {"Latency", "8.3 ms"}});
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void PushCompleteTabLegacy(crimson::Mod& mod, const CrimsonModTabContent* newContent) {
    mod.UpdateTabContent("status", newContent);
}
```

#### C API

```c
void PushCompleteTabC(const CrimsonModMenuApiV1* api, const CrimsonModTabContent* new_content) {
    if (api && CRIMSON_API_HAS(*api, update_tab_content)) {
        api->update_tab_content("com.example.telemetry", "status", new_content);
    }
}
```

<!-- sdk-tabs:end -->

## set_section_visible

Arguments are mod_id, tab_key, section_key, and visible. A positive visible value shows the section; zero hides it. A null or empty tab_key applies to matching loaded sections across the mod's tabs.

The operation updates existing loaded sections and returns 1 when a match is updated. Supply the intended state again when rebuilding content after a refresh.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Show or hide the advanced diagnostics section based on a toggle setting.
void ToggleAdvancedSection(crimson::App& app, bool showAdvanced) {
    app.SetSectionVisible("status", "advanced_sec", showAdvanced);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void ToggleAdvancedSectionLegacy(crimson::Mod& mod, bool showAdvanced) {
    mod.SetSectionVisible("status", "advanced_sec", showAdvanced);
}
```

#### C API

```c
void ToggleAdvancedSectionC(const CrimsonModMenuApiV1* api, int show_advanced) {
    if (api && CRIMSON_API_HAS(*api, set_section_visible)) {
        api->set_section_visible("com.example.telemetry", "status", "advanced_sec", show_advanced);
    }
}
```

<!-- sdk-tabs:end -->

## Scroll helpers

Long telemetry lists and live logs can scroll programmatically using scroll_tab and inspect their current viewport with get_tab_scroll. Scroll modes include CRIMSON_SCROLL_OFFSET, CRIMSON_SCROLL_BOTTOM, CRIMSON_SCROLL_FOLLOW_BOTTOM, and CRIMSON_SCROLL_STOP_FOLLOWING.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Pin a log tab to follow new lines and inspect current scroll metrics.
void FollowLogTail(crimson::App& app) {
    app.ScrollTab("status", CRIMSON_SCROLL_FOLLOW_BOTTOM);

    CrimsonTabScrollState scroll{};
    if (app.GetTabScroll("status", scroll) && scroll.initialized) {
        // scroll.offset, scroll.maximum, and scroll.viewport report virtual 1080p metrics
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void FollowLogTailLegacy(crimson::Mod& mod) {
    mod.ScrollTab("status", CRIMSON_SCROLL_FOLLOW_BOTTOM);

    CrimsonTabScrollState scroll{};
    scroll.struct_size = sizeof(scroll);
    if (mod.GetTabScroll("status", scroll) && scroll.initialized) {
        // Check scroll.at_bottom or scroll.following
    }
}
```

#### C API

```c
void FollowLogTailC(const CrimsonModMenuApiV1* api) {
    if (!api) return;
    if (CRIMSON_API_HAS(*api, scroll_tab)) {
        api->scroll_tab("com.example.telemetry", "status", CRIMSON_SCROLL_FOLLOW_BOTTOM, 0.0f);
    }
    if (CRIMSON_API_HAS(*api, get_tab_scroll)) {
        CrimsonTabScrollState scroll = {0};
        scroll.struct_size = sizeof(scroll);
        api->get_tab_scroll("com.example.telemetry", "status", &scroll);
    }
}
```

<!-- sdk-tabs:end -->

## Choosing an operation

| Situation | Suitable operation |
| --- | --- |
| A progress value or status label changes | update_item or UpdateProgressBar |
| A custom row needs a new height | update_item with updated custom_height |
| A section's visibility changes | set_section_visible |
| A known tab gains or removes several settings | update_tab_content |
| Query callbacks should recalculate a tab | refresh with CRIMSON_REFRESH_TAB |
| The mod adds or removes tabs | refresh with CRIMSON_REFRESH_TABS |
| Mod names or descriptions need a new query | refresh with CRIMSON_REFRESH_MOD_LIST |

Keep update frequency appropriate to the information. A status value can change when its state changes, while a custom render callback can draw animation or rapidly changing visualization directly.
