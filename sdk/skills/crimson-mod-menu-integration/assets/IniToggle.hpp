#pragma once

#include <array>
#include <atomic>
#include <iterator>
#include <utility>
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
        const char* code;
        const char* tab;
        const char* section;
        const char* item;
        const char* description;
    };

    // Canonical CMM codes. Keep the English fallback first.
    static constexpr Labels labelsByCode[] = {
        {"eng", "General", "Display", "Show overlay", "Show the overlay in gameplay."},
        {"zho-cn", "常规", "显示", "显示叠加层", "在游戏过程中显示叠加层。"},
        {"zho-tw", "一般", "顯示", "顯示浮層", "在遊戲中顯示浮層。"},
        {"kor", "일반", "화면", "오버레이 표시", "게임 중 오버레이를 표시합니다."},
        {"jpn", "一般", "表示", "オーバーレイを表示", "ゲーム中にオーバーレイを表示します。"},
        {"ger", "Allgemein", "Anzeige", "Overlay anzeigen", "Zeigt das Overlay im Spiel an."},
        {"fre", "Général", "Affichage", "Afficher la superposition", "Affiche la superposition pendant le jeu."},
        {"spa-es", "General", "Pantalla", "Mostrar superposición", "Muestra la superposición durante la partida."},
        {"spa-mx", "General", "Pantalla", "Mostrar la superposición", "Muestra la superposición durante el juego."},
        {"por-br", "Geral", "Exibição", "Mostrar sobreposição", "Exibe a sobreposição durante o jogo."},
        {"rus", "Общие", "Экран", "Показывать оверлей", "Показывает оверлей во время игры."},
        {"ita", "Generale", "Schermo", "Mostra overlay", "Mostra l'overlay durante il gioco."},
        {"pol", "Ogólne", "Ekran", "Pokaż nakładkę", "Wyświetla nakładkę podczas gry."},
        {"tur", "Genel", "Görüntü", "Katmanı göster", "Oyun sırasında katmanı gösterir."},
        {"ara", "عام", "العرض", "إظهار التراكب", "يعرض التراكب أثناء اللعب."},
    };

    static bool Equals(const char* actual, const char* expected) noexcept {
        return actual && std::strcmp(actual, expected) == 0;
    }

    static CrimsonModSettingItem Item(const Labels& labels, bool enabled) noexcept {
        auto item = crimson::Toggle(kItem, labels.item, kDefault);
        item.description = labels.description;
        item.current_value = crimson::Value(enabled);
        return item;
    }

    // Build in place. Each section points into its own immutable page.
    struct Page {
        const char* code;
        CrimsonModTabDescriptor tab;
        CrimsonModSettingItem items[2];
        CrimsonModSection sections[2];

        explicit Page(const Labels& text) noexcept
            : code(text.code), tab{kTab, text.tab},
              items{Item(text, false), Item(text, true)},
              sections{{"Display", text.section, &items[0], 1, 0, 0, {}},
                       {"Display", text.section, &items[1], 1, 0, 0, {}}} {}
        Page(const Page&) = delete;
        Page& operator=(const Page&) = delete;
    };

    static const Page& Lookup(const char* lang) noexcept {
        static const auto pages = []<std::size_t... I>(std::index_sequence<I...>) {
            return std::array<Page, sizeof...(I)>{Page(labelsByCode[I])...};
        }(std::make_index_sequence<std::size(labelsByCode)>{});
        for (const auto& page : pages)
            if (Equals(lang, page.code)) return page;
        return pages.front();
    }

    static int GetTabs(const char* lang, CrimsonModTabList* out, void*) noexcept {
        if (!out) return 0;
        *out = {&Lookup(lang).tab, 1};
        return 1;
    }

    static int GetContent(const char* tab, const char* lang, CrimsonModTabContent* out,
                          void* user) noexcept {
        if (!out || !user || !Equals(tab, kTab)) return 0;
        const auto enabled = static_cast<IniToggle*>(user)->Working();
        *out = {&Lookup(lang).sections[static_cast<int>(enabled)], 1};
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
