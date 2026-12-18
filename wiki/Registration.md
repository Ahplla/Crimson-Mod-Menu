# Registration and Callbacks

register_mod accepts a CrimsonModRegistration descriptor and returns 1 when accepted, otherwise 0. unregister_mod accepts mod_id and returns 1 when a registered mod is removed, otherwise 0.

## Identity

| Field | Type | Meaning |
| --- | --- | --- |
| abi_version | uint32_t | Set to CRIMSON_MOD_SETTINGS_ABI_VERSION, equal to 1 |
| struct_size | uint32_t | Set to sizeof(CrimsonModRegistration) |
| mod_id | const char* | Stable unique identity, 1 to 80 ASCII letters, digits, underscores, or hyphens |
| fallback_name | const char* | Display name before metadata queries run; null falls back to mod_id |
| mod_version | const char* | Participating mod version string |
| mod_author | const char* | Author or team display name |
| has_homepage | uint8_t | Leave 0 to keep only the mod's own tabs; set 1 to include synthetic homepage tab |
| reserved | Three bytes | Initialize to zero |
| user_data | void* | Mod owned state passed to registration callbacks |

Use mod_id as a persistent identifier across language and version updates.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Wait cleanly for the host outside DllMain, register, and drain callbacks on stop.
crimson::App g_app("example_mod", "Example Mod", "1.0.0", "Author");

void StartMod() {
    if (!g_app.Start()) return;
}

// Stop outside callbacks and the loader lock; unload the module only when this returns true.
bool StopMod() {
    return g_app.TryStop();
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool RegisterModLegacy(crimson::Client& client, crimson::Mod& mod) {
    if (!client.Connect()) return false;
    CrimsonModRegistration reg{};
    reg.fallback_name = "Example Mod";
    reg.mod_version = "1.0.0";
    reg.mod_author = "Author";
    return mod.Register(reg);
}
```

#### C API

```c
int RegisterModC(const CrimsonModMenuApiV1* api) {
    if (!api || !api->register_mod) return 0;
    CrimsonModRegistration reg;
    memset(&reg, 0, sizeof(reg));
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "example_mod";
    reg.fallback_name = "Example Mod";
    reg.mod_version = "1.0.0";
    reg.mod_author = "Author";
    return api->register_mod(&reg);
}
```

<!-- sdk-tabs:end -->

## Metadata, queries, & homepage

Query callbacks receive lang_code and user_data and return nonzero on success. Keep returned strings and arrays valid in stable storage through the host's consumption of the response.

| Registration member | Callback type | Output |
| --- | --- | --- |
| get_mod_info | CrimsonModGetInfoFn | CrimsonModInfo through out_info |
| get_tabs | CrimsonModGetTabsFn | CrimsonModTabList through out_tabs |
| get_tab_content | CrimsonModGetTabContentFn | CrimsonModTabContent through out_content |
| get_homepage | CrimsonModGetHomepageFn | CrimsonModHomepage through out_homepage |

| Type | Field | Meaning |
| --- | --- | --- |
| CrimsonModInfo | mod_name | Localized name shown in the mod list |
| CrimsonModInfo | mod_description | Localized introduction |
| CrimsonModHomepage | title | Homepage title |
| CrimsonModHomepage | summary | Main introduction text |
| CrimsonModHomepage | url | Optional HTTP or HTTPS URL enabling the Mod Page action |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Supply localized mod metadata and optional homepage summary directly on App.
void ConfigureMetadata(crimson::App& app) {
    app.Description("Example mod description.")
       .LocalizedInfo("ger", "Beispiel-Mod", "Lokalisierte Beschreibung.")
       .Homepage("https://example.com/", "Overview", "Introduction summary.");
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static int GetModInfoLegacy(const char*, CrimsonModInfo* out, void*) {
    if (!out) return 0;
    *out = { "Example Mod", "Example mod description." };
    return 1;
}

static int GetTabsLegacy(const char*, CrimsonModTabList* out, void*) {
    static const CrimsonModTabDescriptor kTabs[] = { { "General", "General" } };
    if (!out) return 0;
    *out = { kTabs, 1 };
    return 1;
}
```

#### C API

```c
static int GetModInfoC(const char* lang, CrimsonModInfo* out, void* user) {
    (void)lang; (void)user;
    if (!out) return 0;
    out->mod_name = "Example Mod";
    out->mod_description = "Example mod description.";
    return 1;
}

static int GetTabsC(const char* lang, CrimsonModTabList* out, void* user) {
    static const CrimsonModTabDescriptor kTabs[] = { { "General", "General" } };
    (void)lang; (void)user;
    if (!out) return 0;
    out->tabs = kTabs;
    out->tab_count = 1;
    return 1;
}
```

<!-- sdk-tabs:end -->

## Event callbacks & independent item handlers

| Member | Arguments before user_data | Purpose |
| --- | --- | --- |
| on_setting_changed | tab_key, item_key, new_value | Apply a changed value to mod state |
| on_item_activated | tab_key, item_key | Handle row activation |
| on_button_clicked | tab_key, item_key | Perform a button action |
| reset_defaults | tab_key | Restore one tab, or all tabs when tab_key is null |
| on_save_config | entries, entry_count | Persist supplied settings snapshot |
| on_custom_row_enter, exit, render, input | tab_key, item_key, payload | Interactive custom row callbacks |

set_item_callbacks attaches per-key handlers (on_button and on_activated) independently of tab registration. When using the Latest C++ SDK, chain .OnClick or .OnChange directly on individual items. Choose a single handler per user action so one click never duplicates the effect.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Attach per-item action and change handlers safely using lambdas.
void WireItemCallbacks(crimson::App& app, crimson::Setting<bool>& enabled) {
    auto sec = app.Tab("General", "General").Section("Main", "Main");
    sec.Toggle("Enabled", "Enable feature", enabled)
       .OnBoolChange([&app](bool value) {
           app.LogInfo(value ? "Enabled" : "Disabled");
       });
    sec.Button("RunScan", "Scan now", "Scan", [&app]() {
        app.Toast("Scan started.");
    });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static void OnRunScanButton(const char*, const char*, void* user) {
    auto* mod = static_cast<crimson::Mod*>(user);
    if (mod) mod->ShowToast("Scan started.");
}

void AttachItemHandlersLegacy(crimson::Mod& mod) {
    CrimsonItemCallbacks cb{};
    cb.on_button = &OnRunScanButton;
    cb.button_user_data = &mod;
    mod.SetItemCallbacks("RunScan", &cb);
}
```

#### C API

```c
static void OnRunScanButtonC(const char* mod_id, const char* item_key, void* user) {
    (void)mod_id; (void)item_key; (void)user;
    // Perform action once when RunScan is clicked.
}

void AttachItemHandlersC(const CrimsonModMenuApiV1* api) {
    if (!api || !api->set_item_callbacks) return;
    CrimsonItemCallbacks cb = {0};
    cb.on_button = OnRunScanButtonC;
    api->set_item_callbacks("example_mod", "RunScan", &cb);
}
```

<!-- sdk-tabs:end -->

## Registration ownership

register_mod and unregister_mod identify a mod by mod_id alone. Two mods that load in the same process and use the same identifier therefore act on one registration, and the later unload removes the entry the earlier mod still expects.

register_mod_owned and unregister_mod_owned add an explicit owner handle. Pass zero as the owner to create a registration; the call returns a non-zero handle that belongs to the caller. Pass that handle back to update the same registration, and pass it to unregister_mod_owned to end it. A mismatched handle is refused, so a stale or foreign identifier never removes another mod's registration.

| Call | Owner argument | Result |
| --- | --- | --- |
| register_mod_owned | 0 | Creates or replaces the mod's own registration and returns a new handle |
| register_mod_owned | Existing handle | Updates that registration and returns the same handle |
| register_mod_owned | Foreign handle | Refused, returns 0 |
| unregister_mod_owned | Matching handle | Removes the registration, returns 1 |
| unregister_mod_owned | Zero or foreign handle | Refused, returns 0, registration stays active |

An owned registration cannot be taken over through register_mod with the same identifier, and a registration created through register_mod cannot be claimed by register_mod_owned. Identical identifiers that differ only in letter case are refused as well, because one file system cannot store both. The host identifier CrimsonModMenu is reserved.

Keep the handle for the whole lifetime of the mod and stop with a result you can inspect: a successful stop confirms the host no longer dispatches this mod's callbacks, and a failed stop means at least one callback or hook removal did not finish, so retry before unloading the module. A retry after the obstacle clears performs the cleanup exactly once.

## Lifetime & threads

Callbacks run under a 2000 millisecond default timeout watchdog; keep handlers fast and offload file or network I O to workers. Never wait inside a callback for an unregistering thread. unregister_mod and unregister_mod_owned remove active overlays, custom pages, dialogs, and visible state; finish active workers before unloading. A removal that cannot finish leaves the registration in place so it can be retried, and the call then returns 0. See [Callback timeouts](Callback-Timeouts.md) and [Safety](Safety.md).
