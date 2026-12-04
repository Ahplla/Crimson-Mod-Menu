# External INI workflow

A mod that owns its INI should keep a complete working configuration and a separate snapshot of the last successful disk write. Menu events update working state. Save merges the supplied loaded-tab entries into working state, then sends a complete owned copy to a worker. Discard restores the affected working values from the saved snapshot and reapplies preview effects.

For example, the INI contains General, Level = 70 and Display, Level = 100. If only General is loaded and Level changes to 80, saving exports General but the complete worker job contains 80 and 100. A global reset can change both values even while Display remains unloaded; the worker job must then contain both defaults. Discard before saving restores both original values.

## State and callbacks

The example below uses two integer settings and a worker supplied by the mod. It requires the discard callback capability, which Initialize reports by returning false on a host that lacks it, and uses ordinary host Save and Discard. The worker accepts an owned Config and eventually calls SaveCompleted with that exact Config and the disk result. Returning false from the submit function means no job was accepted and no completion will arrive. Run accepted jobs in order and invoke completion exactly once. SaveCompleted may run on the worker; the mutex protects state shared with menu callbacks.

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

    static int Tab(const char* tab) {
        if (tab && std::strcmp(tab, "General") == 0) return 0;
        if (tab && std::strcmp(tab, "Display") == 0) return 1;
        return -1;
    }
    static bool Valid(const Config& config) {
        return config[0] >= 0 && config[0] <= 100 &&
               config[1] >= 0 && config[1] <= 100;
    }
    static int Tabs(const char*, CrimsonModTabList* out, void*) {
        static const CrimsonModTabDescriptor tabs[] = {
            {"General", "General"}, {"Display", "Display"}
        };
        out->tabs = tabs; out->tab_count = 2; return 1;
    }
    static int Content(const char* tab, const char*, CrimsonModTabContent* out, void* user) {
        auto& self = *static_cast<ExternalIni*>(user);
        const int index = Tab(tab);
        if (index < 0) return 0;
        std::lock_guard lock(self.mutex_);
        static thread_local CrimsonModSettingItem item;
        static thread_local CrimsonModSection section;
        item = crimson::IntSlider("Level", "Level", index ? 100 : 70, 0, 100);
        item.current_value = crimson::Value(self.working_[index]);
        section = {"Values", "Values", &item, 1};
        out->sections = &section; out->section_count = 1; return 1;
    }
    static void Changed(const char* tab, const char* key, const CrimsonSettingValue* value, void* user) {
        const int index = Tab(tab);
        if (index < 0 || !key || std::strcmp(key, "Level") != 0 || !value ||
            value->type != CRIMSON_VALUE_INT || value->int_val < 0 || value->int_val > 100) return;
        auto& self = *static_cast<ExternalIni*>(user);
        std::lock_guard lock(self.mutex_);
        self.working_[index] = value->int_val;
    }
    static void Reset(const char* tab, void* user) {
        auto& self = *static_cast<ExternalIni*>(user);
        std::lock_guard lock(self.mutex_);
        if (!tab || Tab(tab) == 0) self.working_[0] = 70;
        if (!tab || Tab(tab) == 1) self.working_[1] = 100;
    }
    static void Save(const CrimsonModConfigEntry* entries, uint32_t count, void* user) {
        auto& self = *static_cast<ExternalIni*>(user);
        Config complete;
        {
            std::lock_guard lock(self.mutex_);
            if (self.saving_) { self.failed_ = true; return; }
            complete = self.working_;
            for (uint32_t i = 0; i < count; ++i) {
                const auto& entry = entries[i];
                const int index = Tab(entry.tab_key);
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
        std::lock_guard lock(self.mutex_);
        if (self.saving_) { self.failed_ = true; return 0; }
        auto restored = self.working_;
        for (uint32_t i = 0; i < count; ++i) {
            const int index = Tab(tabs[i]);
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
        submit_ = submit; worker_ = worker;
        CrimsonModRegistration registration{};
        registration.fallback_name = "External INI Example";
        registration.user_data = this;
        registration.get_tabs = &Tabs;
        registration.get_tab_content = &Content;
        registration.on_setting_changed = &Changed;
        registration.reset_defaults = &Reset;
        registration.on_save_config = &Save;
        if (!mod_.Register(registration)) return false;
        registered_ = true;
        if (mod_.SetDiscardCallback(&Discard, this)) return true;
        Shutdown();
        return false;
    }
    Config Working() {
        std::lock_guard lock(mutex_);
        return working_;
    }
    bool Failed() {
        std::lock_guard lock(mutex_);
        return failed_;
    }
    void SaveCompleted(Config written, bool success) {
        std::lock_guard lock(mutex_);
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

## Integration responsibilities

1. Outside DllMain, read and validate the entire INI, start the save worker, construct ExternalIni and call Initialize with the selected host module. Use defaults only for genuinely missing configuration; report parse and access errors. On failed initialization, keep the object alive if registration cleanup has not succeeded, and retry cleanup before destruction.
2. The submit function must copy Config into its job queue before returning true. The worker merges these values with unknown INI sections and keys, writes a temporary file, and replaces the destination atomically. Call SaveCompleted with success only after replacement succeeds. On failure, retain the previous file and call SaveCompleted with false. Worker and callback pointers remain owned by the mod.
3. Gameplay hooks read the owned value returned by Working, or the mod reapplies effects after Changed, Reset and Discard. Publish that snapshot with synchronization appropriate to the game's thread requirements. Avoid game API calls from the file worker.
4. Poll Failed on a suitable mod UI callback and display a useful status with a retry action. An additional Save while a job is pending reports failure in this example. Since on_save_config returns void, native Save can clear the menu's pending flag before the worker reports success. The saved snapshot still advances only on success. Use managed tabs with explicit Apply and Discard when this distinction must control navigation or unsaved prompts.
5. Stop new menu and worker submissions before cleanup, coordinate completion of other active callbacks, call Shutdown outside callbacks, drain accepted worker jobs, stop the worker, and only then destroy ExternalIni or unload either module. Keep the object alive while SaveCompleted can still arrive. Do not call Shutdown while holding the state mutex.

The discard callback excludes managed tabs, so an integration that adds them must preserve their separate draft and persistence policy. On older hosts without discard callback support, SetDiscardCallback returns false, so choose a managed workflow at initialization or explain that the native Discard action cannot restore the mod's own live state. See [Settings](Settings.md), [Actions and layout](Actions-and-Layout.md) and [Safety](Safety.md).
