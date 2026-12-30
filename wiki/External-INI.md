# External INI workflow

## Files discovered by Crimson Mod Menu

When you edit a discovered INI file, Save reads the file again and applies only the keys you changed or reset. Edits made elsewhere to other keys stay in the file. If another program changed the same key to a different value, Save keeps your edit pending and reports failure. Review the external value before choosing Discard and making the change again.

Discard reloads the file and clears pending edits only after a successful read. If the file is missing or unreadable, restore access and retry. Saving a pending change will not recreate a missing file.

## Files managed by a registered mod

A mod that owns its INI file should maintain a complete working configuration and a separate snapshot of the last successful disk write. Menu edits update working state; Save merges supplied entries into working state and submits a complete owned copy to a background worker; Discard restores the affected working values from the saved snapshot.

For example, when an INI contains General Level equals 70 and Display Level equals 100, editing only General Level to 80 and saving exports General entries while the worker still writes both 80 and 100 alongside any unknown INI keys. A global reset changes both tabs even if Display was never opened, and Discard before saving restores both saved values.

## Owned snapshots & discard protection

In the Latest C++ SDK, crimson::App tracks working and saved state automatically per item, executes exception-safe OnSaveEntries with deep-copied crimson::OwnedConfigEntry records safe to send across threads, and restores saved snapshots automatically when the player chooses Discard.

In the Legacy 1.1.0 C++ SDK and C API, inspect SetDiscardCallback and copy all CrimsonModConfigEntry strings into owned storage inside on_save_config before returning.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// App delivers deep-copied OwnedConfigEntry values safe to queue onto a save worker thread.
void WireExternalIniPersistence(crimson::App& app,
                                crimson::Setting<int>& generalLevel,
                                crimson::Setting<int>& displayLevel) {
    app.Tab("General", "General")
       .Section("Main", "Values")
       .IntSlider("Level", "General Level", generalLevel, 0, 100);

    app.Tab("Display", "Display")
       .Section("Main", "Values")
       .IntSlider("Level", "Display Level", displayLevel, 0, 100);

    app.OnSaveEntries([&generalLevel, &displayLevel](const std::vector<crimson::OwnedConfigEntry>& entries) {
        // Every entry owns its std::string tab, item, and text fields.
        // Snapshot complete working state here and pass by value to your disk worker.
        const int snapshotGeneral = generalLevel.Get();
        const int snapshotDisplay = displayLevel.Get();
        (void)entries;
        (void)snapshotGeneral;
        (void)snapshotDisplay;
    });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
#include "crimson_mod_menu.hpp"
#include <array>
#include <cstring>
#include <mutex>

class ExternalIni {
public:
    using Config = std::array<int, 2>;
    using Submit = bool (*)(Config, void*);

private:
    crimson::Client client_;
    crimson::Mod mod_{client_, "external_ini_example"};
    std::mutex mutex_;
    Config working_{70, 100}, saved_{70, 100};
    Submit submit_ = nullptr;
    void* worker_ = nullptr;
    bool registered_ = false, saving_ = false, failed_ = false;

    static int TabIndex(const char* tab) {
        if (tab && std::strcmp(tab, "General") == 0) return 0;
        if (tab && std::strcmp(tab, "Display") == 0) return 1;
        return -1;
    }
    static bool Valid(const Config& cfg) {
        return cfg[0] >= 0 && cfg[0] <= 100 && cfg[1] >= 0 && cfg[1] <= 100;
    }
    static int Tabs(const char*, CrimsonModTabList* out, void*) {
        static const CrimsonModTabDescriptor tabs[] = {
            {"General", "General"}, {"Display", "Display"}
        };
        out->tabs = tabs;
        out->tab_count = 2;
        return 1;
    }
    static int Content(const char* tab, const char*, CrimsonModTabContent* out, void* user) {
        auto& self = *static_cast<ExternalIni*>(user);
        const int index = TabIndex(tab);
        if (index < 0) return 0;
        std::lock_guard<std::mutex> lock(self.mutex_);
        static thread_local CrimsonModSettingItem item;
        static thread_local CrimsonModSection section;
        item = crimson::IntSlider("Level", "Level", index ? 100 : 70, 0, 100);
        item.current_value = crimson::Value(self.working_[index]);
        section = {"Values", "Values", &item, 1};
        out->sections = &section;
        out->section_count = 1;
        return 1;
    }
    static void Changed(const char* tab, const char* key, const CrimsonSettingValue* value, void* user) {
        const int index = TabIndex(tab);
        if (index < 0 || !key || std::strcmp(key, "Level") != 0 || !value ||
            value->type != CRIMSON_VALUE_INT || value->int_val < 0 || value->int_val > 100) return;
        auto& self = *static_cast<ExternalIni*>(user);
        std::lock_guard<std::mutex> lock(self.mutex_);
        self.working_[index] = value->int_val;
    }
    static void Reset(const char* tab, void* user) {
        auto& self = *static_cast<ExternalIni*>(user);
        std::lock_guard<std::mutex> lock(self.mutex_);
        if (!tab || TabIndex(tab) == 0) self.working_[0] = 70;
        if (!tab || TabIndex(tab) == 1) self.working_[1] = 100;
    }
    static void Save(const CrimsonModConfigEntry* entries, uint32_t count, void* user) {
        auto& self = *static_cast<ExternalIni*>(user);
        Config complete;
        {
            std::lock_guard<std::mutex> lock(self.mutex_);
            if (self.saving_) { self.failed_ = true; return; }
            complete = self.working_;
            for (uint32_t i = 0; i < count; ++i) {
                const auto& entry = entries[i];
                const int index = TabIndex(entry.tab_key);
                if (index < 0 || !entry.item_key || std::strcmp(entry.item_key, "Level") != 0 ||
                    entry.value.type != CRIMSON_VALUE_INT) { self.failed_ = true; return; }
                complete[index] = entry.value.int_val;
            }
            if (!Valid(complete)) { self.failed_ = true; return; }
            self.working_ = complete;
            self.saving_ = true;
        }
        try {
            if (self.submit_(complete, self.worker_)) return;
        } catch (...) {}
        self.SaveCompleted(complete, false);
    }
    static int Discard(const char* const* tabs, uint32_t count, void* user) {
        auto& self = *static_cast<ExternalIni*>(user);
        std::lock_guard<std::mutex> lock(self.mutex_);
        if (self.saving_) { self.failed_ = true; return 0; }
        auto restored = self.working_;
        for (uint32_t i = 0; i < count; ++i) {
            const int index = TabIndex(tabs[i]);
            if (index < 0) { self.failed_ = true; return 0; }
            restored[index] = self.saved_[index];
        }
        self.working_ = restored;
        return 1;
    }

public:
    bool Initialize(Config loaded, Submit submit, void* worker, HMODULE host) {
        if (registered_ || !Valid(loaded) || !submit || !client_.Connect(host)) return false;
        working_ = saved_ = loaded;
        submit_ = submit;
        worker_ = worker;
        CrimsonModRegistration reg{};
        reg.fallback_name = "External INI Example";
        reg.user_data = this;
        reg.get_tabs = &Tabs;
        reg.get_tab_content = &Content;
        reg.on_setting_changed = &Changed;
        reg.reset_defaults = &Reset;
        reg.on_save_config = &Save;
        if (!mod_.Register(reg)) return false;
        registered_ = true;
        if (mod_.SetDiscardCallback(&Discard, this)) return true;
        Shutdown();
        return false;
    }
    void SaveCompleted(Config written, bool success) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (success) saved_ = written;
        saving_ = false;
        failed_ = !success;
    }
    bool Shutdown() {
        if (registered_ && !mod_.Unregister()) return false;
        registered_ = false;
        return true;
    }
};
```

#### C API

```c
// Copy config entries immediately inside on_save_config before the callback returns.
static void OnSaveConfigC(const CrimsonModConfigEntry* entries, uint32_t count, void* user) {
    (void)user;
    for (uint32_t i = 0; i < count; ++i) {
        if (entries[i].item_key && entries[i].value.type == CRIMSON_VALUE_INT) {
            // Merge into owned state and dispatch an owned copy to a save worker.
        }
    }
}

static int OnDiscardC(const char* const* tabs, uint32_t count, void* user) {
    (void)tabs; (void)count; (void)user;
    // Restore working copy from saved snapshot for every listed tab.
    return 1;
}

void RegisterExternalIniC(const CrimsonModMenuApiV1* api, CrimsonModRegistration* reg) {
    reg->on_save_config = OnSaveConfigC;
    if (api && api->register_mod(reg) && CRIMSON_API_HAS(*api, set_discard_callback)) {
        api->set_discard_callback(reg->mod_id, OnDiscardC, reg->user_data);
    }
}
```

<!-- sdk-tabs:end -->

## Integration responsibilities

1. Outside DllMain, read and validate the entire INI, start the save worker, construct state and call initialization. Use defaults only for genuinely missing keys; report parse or I O errors clearly.
2. Copy snapshot values into the worker queue before returning from save handlers. The worker merges unknown sections, writes a temporary file beside the destination, and replaces atomically.
3. Read committed values cleanly on gameplay hooks and reapply preview state after setting changes, resets, or discards.
4. Stop new menu or worker submissions before unregistering outside callbacks, drain active worker jobs, and keep the host module loaded until cleanup completes. The discard callback excludes managed tabs, which retain host persistence semantics. See [Settings](Settings.md), [Actions and layout](Actions-and-Layout.md) and [Safety](Safety.md).

## Migrating from an INI manager or INIMETA

Mods migrating from an INI manager such as INIMETA or INI Master, or converting JSON overrides into native ASI settings, should inventory every key, type, default, range, hotkey, and gameplay application point before replacing the configuration flow.

1. Remove retired INIMETA or INI Master metadata, build scripts, and obsolete assets from the active mod project while retaining Win32 version resources.
2. Decide between [Host Persistence](Host-Persistence.md) and a mod owned INI:
   1. Use host managed persistence for new or ordinary mods. Enable persistence and read stored values before registration. When importing from a legacy INI, validate every imported value and keep the original file as a backup for rollback.
   2. Keep a mod owned INI when existing file paths, comment preservation, text encoding, or external editing are part of the mod contract. Load and validate the entire file before registration, keep one writer per key, and use the [managed INI parser and updater](Managed-Files.md) or your existing writer with atomic replacement.
3. For JSON override conversions, identify each overridden game value and its original state, verify equivalent runtime behavior before exposing menu controls, define clear precedence between defaults and overrides, keep the original JSON for rollback, and retire overlapping JSON overrides once the ASI takes ownership.
4. Forward every action button through a single callback and every hotkey through a single event producer to avoid duplicate triggers. Handle global resets across all tabs even if some tabs have not been opened yet.
5. Verify Edit, Apply, Save, Discard, single tab and global Reset Defaults, missing or read only INI files, locale switching with fallback, hotkey rebinding, and mod enable toggling before release.
