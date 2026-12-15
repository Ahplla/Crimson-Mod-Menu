#include "Connection.hpp"
#include "IniToggle.hpp"
#include "FixtureMode.hpp"

#ifdef CMM_PROBE_UPSTREAM_LAYOUT
#include <test_api_v1_layout.h>
#endif

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <source_location>
#include <tuple>

namespace {

static_assert(CRIMSON_MOD_MENU_API_V1_BASE_SIZE == 200);

using cmm::integration::Connect;
using cmm::integration::ConnectResult;
using cmm::integration::IniToggle;

void Require(bool ok, const std::source_location where = std::source_location::current()) {
    if (ok) return;
    std::fprintf(stderr, "Probe failed at %s:%u\n", where.file_name(), where.line());
    std::exit(EXIT_FAILURE);
}

struct SaveRequest {
    int count = 0;
    bool value = false;
};

void RecordSave(bool value, void* context) noexcept {
    auto& request = *static_cast<SaveRequest*>(context);
    ++request.count;
    request.value = value;
}

void CheckLanguages(const CrimsonModRegistration& reg, bool enabled) {
    struct Expected { const char *code, *tab, *section, *item, *help; };
    constexpr Expected expected[] = {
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
    auto query = [&](const char* code, const Expected& e) {
        CrimsonModTabList tabs{};
        CrimsonModTabContent content{};
        Require(reg.get_tabs(code, &tabs, reg.user_data) == 1);
        Require(tabs.tab_count == 1 && tabs.tabs);
        Require(std::strcmp(tabs.tabs[0].key, "General") == 0);
        Require(std::strcmp(tabs.tabs[0].title, e.tab) == 0);
        Require(reg.get_tab_content("General", code, &content, reg.user_data) == 1);
        Require(content.section_count == 1 && content.sections);
        const auto& section = content.sections[0];
        Require(std::strcmp(section.key, "Display") == 0);
        Require(std::strcmp(section.title, e.section) == 0);
        Require(section.item_count == 1 && section.items);
        const auto& item = section.items[0];
        Require(std::strcmp(item.key, "OverlayEnabled") == 0);
        Require(std::strcmp(item.title, e.item) == 0);
        Require(std::strcmp(item.description, e.help) == 0);
        Require(item.current_value.bool_val == static_cast<unsigned char>(enabled) && item.default_value.bool_val == 1);
    };
    for (const auto& e : expected) query(e.code, e);
    for (const char* code : {"unsupported", "", static_cast<const char*>(nullptr)})
        query(code, expected[0]);
    for (const auto& e : expected) query(e.code, e);
}

void CheckSettings(const CrimsonModRegistration& reg, const IniToggle& settings,
                   SaveRequest& request) {
    Require(reg.get_tabs && reg.get_tab_content && reg.on_setting_changed &&
            reg.reset_defaults && reg.on_save_config);
    CheckLanguages(reg, false);
    CrimsonModTabList tabs{};
    Require(reg.get_tabs("por-br", &tabs, reg.user_data) == 1);
    Require(tabs.tab_count == 1 && std::strcmp(tabs.tabs[0].title, "Geral") == 0);
    Require(std::strcmp(tabs.tabs[0].key, "General") == 0);
    CrimsonModTabContent pt{};
    Require(reg.get_tab_content("General", "por-br", &pt, reg.user_data) == 1);
    Require(pt.section_count == 1 && pt.sections[0].item_count == 1);
    const auto& alternate = pt.sections[0].items[0];
    Require(std::strcmp(alternate.title, "Mostrar sobreposição") == 0);
    Require(alternate.current_value.bool_val == 0 && alternate.default_value.bool_val == 1);

    const auto on = crimson::Value(true);
    auto invalid = on;
    invalid.bool_val = 2;
    const auto wrong_type = crimson::Value(1);
    reg.on_setting_changed("ForeignTab", "OverlayEnabled", &on, reg.user_data);
    reg.on_setting_changed("General", "ForeignItem", &on, reg.user_data);
    reg.on_setting_changed("General", "OverlayEnabled", &invalid, reg.user_data);
    reg.on_setting_changed("General", "OverlayEnabled", &wrong_type, reg.user_data);
    Require(!settings.Working());
    reg.on_setting_changed("General", "OverlayEnabled", &on, reg.user_data);
    Require(settings.Working() && request.count == 0);

    CheckLanguages(reg, true);
    CrimsonModTabContent fallback{};
    Require(reg.get_tab_content("General", "unsupported", &fallback, reg.user_data) == 1);
    const auto& english = fallback.sections[0].items[0];
    Require(std::strcmp(english.title, "Show overlay") == 0);
    Require(std::strcmp(alternate.key, english.key) == 0);
    Require(english.current_value.bool_val == 1 && alternate.current_value.bool_val == 0);

    const CrimsonModConfigEntry entries[] = {
        {"Other", "OverlayEnabled", on},
        {"General", "OverlayEnabled", invalid},
        {"General", "OverlayEnabled", crimson::Value(false)},
    };
    reg.on_save_config(entries, 2, reg.user_data);
    Require(request.count == 0);
    reg.on_save_config(entries, 3, reg.user_data);
    Require(request.count == 1 && !request.value);

    const auto off = crimson::Value(false);
    reg.on_setting_changed("General", "OverlayEnabled", &off, reg.user_data);
    reg.reset_defaults("Other", reg.user_data);
    Require(!settings.Working());
    reg.reset_defaults(nullptr, reg.user_data);
    Require(settings.Working() && request.count == 1);
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    Require(argc == 2);
    constexpr wchar_t module_name[] = L"CrimsonModMenu.asi";
    CrimsonModMenuApiV1 api{};
    Require(Connect(GetModuleHandleW(module_name), api) == ConnectResult::HostAbsent);
    Require(Connect(GetModuleHandleW(nullptr), api) == ConnectResult::ApiUnavailable);

    const HMODULE fixture = LoadLibraryW(argv[1]);
    Require(fixture != nullptr && GetModuleHandleW(module_name) == fixture);
    using SetMode = void (*)(FixtureMode);
    using GetRegistration = const CrimsonModRegistration* (*)();
    const auto set_mode = std::bit_cast<SetMode>(GetProcAddress(fixture, "CmmProbe_SetMode"));
    const auto get_registration =
        std::bit_cast<GetRegistration>(GetProcAddress(fixture, "CmmProbe_Registration"));
    Require(set_mode && get_registration);

    const FixtureMode invalid[] = {
        FixtureMode::QueryRejected, FixtureMode::WrongVersion, FixtureMode::TooShort,
        FixtureMode::PartialMember, FixtureMode::TooLarge, FixtureMode::NullBaseMember,
        FixtureMode::NullOldTailMember, FixtureMode::NullTooltip,
        FixtureMode::NullKnowledgePopup, FixtureMode::NullRadial, FixtureMode::NullDiscard,
        FixtureMode::NullFirstUnchecked, FixtureMode::NullFirstAppended,
        FixtureMode::NullIniUpdate, FixtureMode::NullLastUnchecked,
    };
    for (const auto mode : invalid) {
        set_mode(FixtureMode::Full);
        Require(Connect(fixture, api) == ConnectResult::Ready);
        Require(CRIMSON_API_HAS(api, set_item_radial));
        Require(CRIMSON_API_HAS(api, file_import_legacy));
        Require(CRIMSON_API_HAS(api, ini_update) && CRIMSON_API_HAS(api, prepare_hook_memory));
        set_mode(mode);
        Require(Connect(fixture, api) == ConnectResult::ApiUnavailable);
        Require(api.struct_size == 0 && !api.register_mod && !api.set_item_radial && !api.file_import_legacy);
    }

    set_mode(FixtureMode::Prefix384);
    Require(Connect(fixture, api) == ConnectResult::Ready && api.struct_size == 384);
    Require(CRIMSON_API_HAS(api, set_hotkey_listener));
    Require(!CRIMSON_API_HAS(api, set_item_tooltip) && !api.set_item_tooltip);

    set_mode(FixtureMode::Prefix408);
    Require(Connect(fixture, api) == ConnectResult::Ready && api.struct_size == 408);
    Require(CRIMSON_API_HAS(api, set_item_radial) && !CRIMSON_API_HAS(api, set_discard_callback));

    set_mode(FixtureMode::Prefix488);
    Require(Connect(fixture, api) == ConnectResult::Ready && api.struct_size == 488);
    Require(CRIMSON_API_HAS(api, set_discard_callback) && !CRIMSON_API_HAS(api, configure_mod_log));

    set_mode(FixtureMode::Prefix680);
    Require(Connect(fixture, api) == ConnectResult::Ready && api.struct_size == 680);
    Require(CRIMSON_API_HAS(api, get_hook_diagnostics) && !CRIMSON_API_HAS(api, get_overlay_frame_info));
    Require(!CRIMSON_API_HAS(api, file_import_legacy) && !api.file_import_legacy);

    set_mode(FixtureMode::Prefix792);
    Require(Connect(fixture, api) == ConnectResult::Ready && api.struct_size == 792);
    Require(CRIMSON_API_HAS(api, file_import_legacy) && !CRIMSON_API_HAS(api, file_copy));
    Require(!CRIMSON_API_HAS(api, ini_update) && !api.ini_update && !api.prepare_hook_memory);

    // Test each new capability at the last prefix that excludes it.
    for (const auto& tail : {
        std::tuple{960u, FixtureMode::Prefix960, FixtureMode::NullBackend},
        std::tuple{968u, FixtureMode::Prefix968, FixtureMode::NullKeyHints},
        std::tuple{976u, FixtureMode::Prefix976, FixtureMode::NullFunctionIcon}}) {
        const auto [size, prefix, malformed] = tail;
        if (sizeof(api) <= size) continue;
        set_mode(prefix);
        Require(Connect(fixture, api) == ConnectResult::Ready && api.struct_size == size);
        Require(CRIMSON_API_HAS(api, prepare_hook_memory));
        set_mode(malformed);
        Require(Connect(fixture, api) == ConnectResult::ApiUnavailable && api.struct_size == 0);
    }

    SaveRequest request;
    IniToggle settings(false, RecordSave, &request);
    const auto reg = settings.Registration("cmm_template_probe", "Probe", "0.1", "Fixture");
    set_mode(FixtureMode::Full);
    Require(Connect(fixture, api) == ConnectResult::Ready);
    Require(api.struct_size == sizeof(api));
    auto invalid_reg = reg;
    ++invalid_reg.abi_version;
    Require(api.register_mod(&invalid_reg) == 0 && get_registration() == nullptr);
    invalid_reg = reg;
    --invalid_reg.struct_size;
    Require(api.register_mod(&invalid_reg) == 0 && get_registration() == nullptr);

    set_mode(FixtureMode::RegisterRejected);
    Require(Connect(fixture, api) == ConnectResult::Ready);
    Require(api.register_mod(&reg) == 0 && get_registration() == nullptr && !settings.Working());

    for (const auto mode : {FixtureMode::Prefix200, FixtureMode::Full}) {
        set_mode(mode);
        Require(Connect(fixture, api) == ConnectResult::Ready);
        Require((mode == FixtureMode::Full) == !!CRIMSON_API_HAS(api, set_hotkey_listener));
        Require(api.register_mod(&reg) == 1);
        const auto* live = get_registration();
        Require(live && live->user_data == &settings);
        if (mode == FixtureMode::Full) CheckSettings(*live, settings, request);
        Require(api.unregister_mod(reg.mod_id) == 1 && get_registration() == nullptr);
    }

    api = {};
    Require(FreeLibrary(fixture) != 0);
    Require(Connect(GetModuleHandleW(module_name), api) == ConnectResult::HostAbsent);
    std::puts("CMM offline probe passed.");
}
