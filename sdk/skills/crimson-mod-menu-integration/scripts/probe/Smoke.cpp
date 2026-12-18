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

void CheckSettings(const CrimsonModRegistration& reg, const IniToggle& settings,
                   SaveRequest& request) {
    Require(reg.get_tabs && reg.get_tab_content && reg.on_setting_changed &&
            reg.reset_defaults && reg.on_save_config);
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
        std::tuple{976u, FixtureMode::Prefix976, FixtureMode::NullFunctionIcon},
        std::tuple{984u, FixtureMode::Prefix984, FixtureMode::NullSaveFailure},
        std::tuple{992u, FixtureMode::Prefix992, FixtureMode::NullIsInputCaptured},
        std::tuple{1000u, FixtureMode::Prefix1000, FixtureMode::NullRegisterModOwned},
        std::tuple{1008u, FixtureMode::Prefix1008, FixtureMode::NullUnregisterModOwned},
        std::tuple{1016u, FixtureMode::Prefix1016, FixtureMode::NullOpenCustomPageOwned},
        std::tuple{1024u, FixtureMode::Prefix1024, FixtureMode::NullSetOverlayLayerOwned},
        std::tuple{1032u, FixtureMode::Prefix1032, FixtureMode::NullSubmitDrawCommands},
        std::tuple{1040u, FixtureMode::Prefix1040, FixtureMode::NullDrawEditor},
        std::tuple{1048u, FixtureMode::Prefix1048, FixtureMode::NullGetFontInfo},
        std::tuple{1056u, FixtureMode::Prefix1056, FixtureMode::NullSetDrawLayer},
        std::tuple{1064u, FixtureMode::Prefix1064, FixtureMode::NullMeasureText},
        std::tuple{1072u, FixtureMode::Prefix1072, FixtureMode::NullCreateImage},
        std::tuple{1080u, FixtureMode::Prefix1080, FixtureMode::NullDestroyImage}}) {
        const auto [size, prefix, malformed] = tail;
        if (sizeof(api) <= size) continue;
        set_mode(prefix);
        Require(Connect(fixture, api) == ConnectResult::Ready && api.struct_size == size);
        Require(CRIMSON_API_HAS(api, prepare_hook_memory));
        set_mode(malformed);
        Require(Connect(fixture, api) == ConnectResult::ApiUnavailable && api.struct_size == 0);
    }

    const auto renderLayer = std::bit_cast<uint32_t (*)()>(GetProcAddress(fixture, "CmmProbe_RenderLayer"));
    Require(renderLayer != nullptr);
    struct DrawTest {
        crimson::Client client;
        bool drew = false;
    } drawTest;
    set_mode(FixtureMode::Prefix1032);
    Require(drawTest.client.Connect(fixture));
    crimson::DrawList unavailable;
    unavailable.Line({0,0}, {1,1}, {{255,255,255,255},1});
    CrimsonTextMetrics metrics{};
    metrics.struct_size = sizeof(metrics);
    Require(!drawTest.client.Submit(unavailable));
    Require(!drawTest.client.MeasureText("Probe", nullptr, 0, 0, &metrics));
    set_mode(FixtureMode::Full);
    Require(drawTest.client.Connect(fixture));
    // Submit consumes the list even when the host has no draw entry point.
    unavailable.Line({0,0}, {1,1}, {{255,255,255,255},1});
    Require(!drawTest.client.Submit(unavailable));
    Require(drawTest.client.MeasureText(L"Probe", nullptr, 0, 0, &metrics));
    Require(metrics.width == 48 && metrics.height == 18 && metrics.line_count == 1);

    SaveRequest request;
    IniToggle settings(false, RecordSave, &request);
    const auto reg = settings.Registration("cmm_template_probe", "Probe", "0.1", "Fixture");
    set_mode(FixtureMode::Full);
    Require(Connect(fixture, api) == ConnectResult::Ready);
    Require(api.struct_size == sizeof(api));
    // 旧绘图槽位仍可调用并报告失败。
    // Retired drawing slots remain callable and report failure.
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable: 4996)
#endif
    Require(api.draw_text_utf8 && api.draw_text_utf8(nullptr, "Retired", 0, 0, 100, 30, nullptr) == 0);
#if defined(_MSC_VER)
#pragma warning(pop)
#endif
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
        if (mode == FixtureMode::Full) {
            CheckSettings(*live, settings, request);
            CrimsonDrawLayer descriptor{};
            descriptor.struct_size = sizeof(descriptor);
            descriptor.layer.fields = CRIMSON_OVERLAY_CONTENT;
            descriptor.layer.user_data = &drawTest;
            descriptor.layer.on_render = [](const char*, const CrimsonOverlayRenderContext* frame, void* user) {
                auto& test = *static_cast<DrawTest*>(user);
                Require(frame && frame->width == 320 && !frame->d2d1_render_target && !frame->dwrite_factory);
                crimson::DrawList list;
                list.Rect({10,10}, {150,42}, {{30,30,30,220}}, 4);
                list.Text({16,14}, {140,40}, "Probe overlay");
                test.drew = test.client.Submit(list) && list.Size() == 0;
            };
            Require(drawTest.client.SetLayer(reg.mod_id, "probe.hud", descriptor));
            Require(renderLayer() == 2 && drawTest.drew);
            Require(drawTest.client.RemoveLayer(reg.mod_id, "probe.hud") && renderLayer() == 0);
        }
        Require(api.unregister_mod(reg.mod_id) == 1 && get_registration() == nullptr);
    }

    api = {};
    Require(FreeLibrary(fixture) != 0);
    Require(Connect(GetModuleHandleW(module_name), api) == ConnectResult::HostAbsent);
    std::puts("CMM offline probe passed.");
}
