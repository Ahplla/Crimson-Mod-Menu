#pragma once

#include <atomic>
#include <cstring>

#include <crimson_mod_menu.hpp>

namespace cmm::integration {

// Example for one live Boolean option. Adapt its state to the mod's existing
// configuration and replace the example IDs before registering it.
class IniToggle {
public:
    // Queue or record the validated value in existing mod-owned storage.
    // Report rejection or disk failure through the mod's own facilities.
    using RequestSave = void(bool enabled, void* context) noexcept;

    IniToggle(bool loaded_value, RequestSave& request_save, void* context) noexcept
        : working_(loaded_value), request_save_(request_save), context_(context) {}

    bool Working() const noexcept { return working_.load(); }

    CrimsonModRegistration Registration(const char* mod_id, const char* name,
                                        const char* version, const char* author) noexcept {
        CrimsonModRegistration reg{};
        reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
        reg.struct_size = sizeof(reg);
        reg.mod_id = mod_id;
        reg.fallback_name = name;
        reg.mod_version = version;
        reg.mod_author = author;
        reg.user_data = this;
        reg.get_tabs = &GetTabs;
        reg.get_tab_content = &GetContent;
        reg.on_setting_changed = &OnChange;
        reg.reset_defaults = &Reset;
        reg.on_save_config = &OnSave;
        return reg;
    }

private:
    static constexpr char kTab[] = "General";
    static constexpr char kItem[] = "OverlayEnabled";
    static constexpr bool kDefault = true;

    struct Labels {
        const char* tab;
        const char* section;
        const char* item;
        const char* description;
    };

    static constexpr Labels kEnglish{"General", "Display", "Show overlay",
                                     "Show the overlay in gameplay."};
    // Distinct labels demonstrate localized responses without shipping translations.
    static constexpr Labels kAlternate{"Settings", "Visuals", "Show the overlay",
                                       "Displays the overlay during gameplay."};

    static bool Equals(const char* actual, const char* expected) noexcept {
        return actual && std::strcmp(actual, expected) == 0;
    }

    static bool UsesAlternateLabels(const char* lang) noexcept { return Equals(lang, "por-br"); }

    static int GetTabs(const char* lang, CrimsonModTabList* out, void*) noexcept {
        if (!out) return 0;
        static constexpr CrimsonModTabDescriptor en{kTab, kEnglish.tab};
        static constexpr CrimsonModTabDescriptor pt{kTab, kAlternate.tab};
        *out = {UsesAlternateLabels(lang) ? &pt : &en, 1};
        return 1;
    }

    static CrimsonModSettingItem Item(const Labels& labels, bool enabled) noexcept {
        auto item = crimson::Toggle(kItem, labels.item, kDefault);
        item.description = labels.description;
        item.current_value = crimson::Value(enabled);
        return item;
    }

    static int GetContent(const char* tab, const char* lang, CrimsonModTabContent* out,
                          void* user) noexcept {
        if (!out || !user || !Equals(tab, kTab)) return 0;

        // Immutable snapshots remain valid even if another query runs concurrently.
        static const CrimsonModSettingItem en_items[] = {Item(kEnglish, false), Item(kEnglish, true)};
        static const CrimsonModSettingItem pt_items[] = {Item(kAlternate, false), Item(kAlternate, true)};
        static const CrimsonModSection en_sections[] = {
            {"Display", kEnglish.section, &en_items[0], 1, 0, 0, {}},
            {"Display", kEnglish.section, &en_items[1], 1, 0, 0, {}},
        };
        static const CrimsonModSection pt_sections[] = {
            {"Display", kAlternate.section, &pt_items[0], 1, 0, 0, {}},
            {"Display", kAlternate.section, &pt_items[1], 1, 0, 0, {}},
        };
        const auto& sections = UsesAlternateLabels(lang) ? pt_sections : en_sections;
        *out = {&sections[static_cast<int>(static_cast<IniToggle*>(user)->Working())], 1};
        return 1;
    }

    static bool IsValid(const char* tab, const char* item,
                        const CrimsonSettingValue& value) noexcept {
        return Equals(tab, kTab) && Equals(item, kItem) &&
               value.type == CRIMSON_VALUE_BOOL && value.bool_val <= 1;
    }

    static void OnChange(const char* tab, const char* item,
                         const CrimsonSettingValue* value, void* user) noexcept {
        if (user && value && IsValid(tab, item, *value)) {
            static_cast<IniToggle*>(user)->working_.store(value->bool_val != 0);
        }
    }

    static void Reset(const char* tab, void* user) noexcept {
        if (user && (!tab || Equals(tab, kTab))) {
            static_cast<IniToggle*>(user)->working_.store(kDefault);
        }
    }

    static void OnSave(const CrimsonModConfigEntry* entries, uint32_t count, void* user) noexcept {
        if (!user || !entries) return;
        auto& self = *static_cast<IniToggle*>(user);
        for (uint32_t i = 0; i < count; ++i) {
            const auto& entry = entries[i];
            if (IsValid(entry.tab_key, entry.item_key, entry.value)) {
                self.request_save_(entry.value.bool_val != 0, self.context_);
                return;
            }
        }
    }

    std::atomic<bool> working_;
    RequestSave& request_save_;
    void* const context_;
};

}  // namespace cmm::integration
