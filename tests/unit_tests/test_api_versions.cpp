// 覆盖版本边界、客户端重试和合并后的真实业务操作。
// Cover version boundaries, client retry and consolidated business operations.
#include "crimson_mod_menu.hpp"
#include "test_api_access.h"
#include "test_api_v1_layout.h"
#include "test_gfx_record.h"
#include "cmm_headless_render.h"
#include "api/cmm_draw_scope.h"
#include "mod_discovery/cmm_registry.h"
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <thread>

// 拒绝计数与那一行日志由实现侧暴露，便于把"只记一次"当成可断言的规则。
// The refusal counts and the single log line are exposed by the implementation so "logged once" stays an
// assertable rule rather than an observability hope.
namespace cmm::api {
extern std::atomic<unsigned> gameFrameRefusals;
extern std::atomic<unsigned> gameFrameLogEntries;
extern std::atomic<bool> gameFrameRefusalLogged;
extern std::atomic<bool> gameFrameLogEmitted;
extern std::atomic<int> gameFrameBackendOverride;
} // namespace cmm::api

#define API_EXPECT(condition) do { if (!(condition)) { std::printf("[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (false)
extern "C" int TestApiFromC(void);

namespace {
struct OverlayDrawProbe {
    int calls = 0;
    bool legacySlotsNull = false;
    bool submitted = false;
};

// 绘制回调验证旧图形槽位为空时，宿主内部目标仍能接收公共绘制命令。
// Verify the host's internal target still accepts public draw commands while the legacy graphics slots stay null.
void DrawOverlayProbe(const char*, const CrimsonOverlayRenderContext* context, void* userData) {
    auto* probe = static_cast<OverlayDrawProbe*>(userData);
    if (!probe || !context) return;
    ++probe->calls;
    probe->legacySlotsNull = !context->d2d1_render_target && !context->dwrite_factory && !context->font_collection;
    const CrimsonPathPoint clipPoints[]{{4.0f, 5.0f}, {24.0f, 5.0f}, {14.0f, 25.0f}};
    CrimsonDrawCommand commands[5]{};
    commands[0].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
    commands[0].left = 4.0f; commands[0].top = 5.0f;
    commands[0].right = 24.0f; commands[0].bottom = 25.0f;
    commands[1].kind = CRIMSON_DRAW_STATE_CLIP_PATH;
    commands[1].left = 4.0f; commands[1].top = 5.0f;
    commands[1].right = 24.0f; commands[1].bottom = 25.0f;
    commands[1].path_points = clipPoints;
    commands[1].path_point_count = 3;
    commands[2].kind = CRIMSON_DRAW_FILL_RECT;
    commands[2].left = 0.0f; commands[2].top = 0.0f;
    commands[2].right = 32.0f; commands[2].bottom = 32.0f;
    commands[2].color = CrimsonColorRGBA{255, 0, 0, 255};
    commands[3].kind = CRIMSON_DRAW_STATE_POP;
    commands[4].kind = CRIMSON_DRAW_STATE_POP;
    probe->submitted = TestApi().submit_draw_commands(commands, 5) != 0;
}

// 游戏画面声明的观测值：拒绝次数、日志行数与日志标志。
// Observable state of a game-frame declaration: refusals, log lines and the log flag.
struct GameFrameCounters {
    unsigned refusals = 0;
    unsigned logEntries = 0;
    bool loggedFlag = false;
};

GameFrameCounters ReadGameFrameCounters() {
    return {cmm::api::gameFrameRefusals.load(), cmm::api::gameFrameLogEntries.load(),
            cmm::api::gameFrameRefusalLogged.load()};
}

// 每个用例前清零，避免用例顺序决定结果。
// Clear before every case so test order never decides the outcome.
void ResetGameFrameCounters() {
    cmm::api::gameFrameRefusals.store(0);
    cmm::api::gameFrameLogEntries.store(0);
    cmm::api::gameFrameRefusalLogged.store(false);
    cmm::api::gameFrameLogEmitted.store(false);
}

// 声明游戏画面的图层描述：内容是必填项，回调二选一。
// A layer descriptor that declares the game frame: content is required and exactly one callback is set.
CrimsonDrawLayer GameFrameLayer() {
    CrimsonDrawLayer draw{};
    draw.struct_size = sizeof(draw);
    draw.layer.fields = CRIMSON_OVERLAY_CONTENT | CRIMSON_OVERLAY_GAME_FRAME;
    draw.layer.on_render = [](const char*, const CrimsonOverlayRenderContext*, void*) {};
    return draw;
}

// 声明游戏画面的图层命令：BEGIN 携带 paint->layer，END 收尾。
// Layer commands declaring the game frame: BEGIN carries paint->layer and END closes it.
void GameFrameLayerCommands(CrimsonDrawCommand (&commands)[2], CrimsonDrawPaint& paint, CrimsonLayerEffect& effect) {
    effect = {};
    effect.struct_size = sizeof(effect);
    effect.left = 0.0f;
    effect.top = 0.0f;
    effect.right = 64.0f;
    effect.bottom = 64.0f;
    effect.opacity = 1.0f;
    effect.include_game_frame = 1;
    paint = {};
    paint.struct_size = sizeof(paint);
    paint.layer = &effect;
    commands[0] = {};
    commands[0].kind = CRIMSON_DRAW_LAYER_BEGIN;
    commands[0].left = 0.0f;
    commands[0].top = 0.0f;
    commands[0].right = 64.0f;
    commands[0].bottom = 64.0f;
    commands[0].paint = &paint;
    commands[1] = {};
    commands[1].kind = CRIMSON_DRAW_LAYER_END;
}
} // namespace

int TestApiVersionNegotiation() {
    CrimsonModMenuApiV1 api{};
    API_EXPECT(CrimsonModMenu_GetApi(1, &api, sizeof(api)));
    API_EXPECT(api.api_version == 1 && api.struct_size == sizeof(api));
    API_EXPECT(api.draw_text_editor && !api.draw_text_editor(0, nullptr, 0, 0, 1, 1, nullptr));
    API_EXPECT(api.copy_game_font && !api.copy_game_font(nullptr, 0, nullptr));
    API_EXPECT(api.game_font_revision && !api.game_font_revision());
    API_EXPECT(api.set_overlay_layer && !api.set_overlay_layer("a", "b", nullptr));
    API_EXPECT(api.set_overlay_layer_owned && !api.set_overlay_layer_owned("a", "b", nullptr, nullptr));
    // 已移除的帧信息查询保留槽位并恒返回 0，后续成员的偏移因此保持不变
    // The removed frame-info query keeps its slot and always returns 0, so later member offsets stay unchanged
    API_EXPECT(api.get_overlay_frame_info && api.get_overlay_frame_info(nullptr) == 0);
    std::array<unsigned char, sizeof(api) + 16> buffer;
    buffer.fill(0xa5);
    const auto original = buffer;
    for (const auto version : {0u, 2u, 0xffffffffu}) {
        API_EXPECT(!CrimsonModMenu_GetApi(version, buffer.data(), static_cast<uint32_t>(buffer.size())));
        API_EXPECT(buffer == original);
    }
    for (uint32_t size = 0; size < sizeof(api); ++size) {
        buffer=original;
        const bool valid=size>=CRIMSON_MOD_MENU_API_V1_BASE_SIZE && (size-CRIMSON_MOD_MENU_API_V1_BASE_SIZE)%8==0;
        API_EXPECT(bool(CrimsonModMenu_GetApi(1,buffer.data(),size))==valid);
        if (!valid) API_EXPECT(buffer==original);
        else {
            uint32_t copied=0;
            std::memcpy(&copied,buffer.data()+4,sizeof(copied));
            API_EXPECT(copied==size);
            API_EXPECT(std::memcmp(buffer.data(),&api,sizeof(api.api_version))==0);
            API_EXPECT(std::memcmp(buffer.data()+8,reinterpret_cast<const unsigned char*>(&api)+8,size-8)==0);
            for (size_t i=size;i<buffer.size();++i) API_EXPECT(buffer[i]==0xa5);
        }
    }
    API_EXPECT(!CrimsonModMenu_GetApi(1, nullptr, sizeof(api)));
    API_EXPECT(CrimsonModMenu_GetApi(1, buffer.data(), static_cast<uint32_t>(buffer.size())));
    for (size_t i = sizeof(api); i < buffer.size(); ++i) API_EXPECT(buffer[i] == 0xa5);
    api.register_mod = nullptr;
    CrimsonModMenuApiV1 other{};
    std::thread query([&] { CrimsonModMenu_GetApi(1, &other, sizeof(other)); });
    query.join();
    API_EXPECT(other.register_mod && !api.register_mod);
    API_EXPECT(crimson::LoadApi(api));
    // 单一协商入口是产品约束，旧分散导出不应继续出现在宿主符号表。
    // A single negotiation entry is a product requirement; former feature exports must be absent from the host symbol table.
    for (const auto* symbol : {"CrimsonModMenu_GetAudioApi","CrimsonModMenu_GetHotkeyApi","CrimsonModMenu_SetItemChart",
                              "CrimsonModMenu_ShowToast","CrimsonModMenu_CopyGameFont","CrimsonModMenu_EnableHostPersistence"})
        API_EXPECT(!GetProcAddress(GetModuleHandleW(nullptr),symbol));
    API_EXPECT(TestApiFromC() == 0);
    CrimsonModRegistration reg{};
    reg.mod_id = "api_contract";
    reg.abi_version = 2;
    reg.struct_size = sizeof(reg);
    API_EXPECT(!api.register_mod(&reg));
    reg.abi_version = 1;
    --reg.struct_size;
    API_EXPECT(!api.register_mod(&reg));
    reg.struct_size = sizeof(reg);
    API_EXPECT(api.register_mod(&reg) && api.unregister_mod(reg.mod_id));
    API_EXPECT(!api.register_mod(nullptr));
    API_EXPECT(!api.update_item(nullptr, nullptr, nullptr, nullptr));
    API_EXPECT(!api.draw_text_utf8(nullptr, "text", 0, 0, 10, 10, nullptr));
    crimson::Client client;
    API_EXPECT(client.Connect());
    crimson::TextEditor editor(client, "世界", 32);
    API_EXPECT(editor.GetText() == "世界" && editor.SetText("v1"));
    crimson::TextEditor moved(std::move(editor));
    API_EXPECT(moved.GetText() == "v1" && editor.GetText().empty());
    crimson::TextEditor assigned(client);
    assigned = std::move(moved);
    API_EXPECT(assigned.GetText() == "v1" && moved.GetText().empty());
    std::printf("[PASS] TestApiVersionNegotiation\n");
    return 0;
}

int TestApiClientNegotiation() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    struct Fixture {
        HMODULE module;
        ~Fixture() { if (module) FreeLibrary(module); }
    } fixture{LoadLibraryW((std::filesystem::path(path).parent_path() / L"cmm_api_query_host.dll").c_str())};
    API_EXPECT(fixture.module);
    auto configure = reinterpret_cast<void (*)(const CrimsonModMenuApiV1*, int)>(GetProcAddress(fixture.module, "CmmFixture_SetApi"));
    API_EXPECT(configure);
    CrimsonModMenuApiV1 source{}, api{};
    API_EXPECT(crimson::LoadApi(source));
    crimson::Client client;
    API_EXPECT(!client.Connect(nullptr));
    for (int mode = 0; mode < 5; ++mode) {
        configure(&source, mode);
        api = source;
        API_EXPECT(!crimson::LoadApi(api, fixture.module));
        API_EXPECT(!api.register_mod && !api.api_version);
        API_EXPECT(!client.Connect(fixture.module) && !client);
    }
    // 模拟宿主声明完整表但遗漏任意一个功能，客户端必须拒绝并清零。
    // Simulate a host advertising a complete table but omitting any operation; the client must reject and clear it.
#define MISSING_MEMBER(member) do { auto bad=source; bad.member=nullptr; configure(&bad,5); api=source; API_EXPECT(!crimson::LoadApi(api,fixture.module) && !api.register_mod && !api.ui_sound_event_name); } while(false)
    MISSING_MEMBER(set_item_tooltip);
    MISSING_MEMBER(show_knowledge_popup);
    MISSING_MEMBER(set_item_radial);
    MISSING_MEMBER(set_item_radial_options);
    MISSING_MEMBER(set_item_radial_state);
    MISSING_MEMBER(scroll_tab);
    MISSING_MEMBER(get_tab_scroll);
    MISSING_MEMBER(is_mod_enabled);
    MISSING_MEMBER(set_enabled_listener);
    MISSING_MEMBER(set_discard_callback);
    MISSING_MEMBER(show_input_dialog);
    MISSING_MEMBER(show_multiline_input_dialog);
    MISSING_MEMBER(open_custom_page_ex);
    MISSING_MEMBER(register_mod);
    MISSING_MEMBER(unregister_mod);
    MISSING_MEMBER(set_binding_filter);
    MISSING_MEMBER(update_item);
    MISSING_MEMBER(create_text_editor);
    MISSING_MEMBER(destroy_text_editor);
    MISSING_MEMBER(default_text_editor_style);
    MISSING_MEMBER(submit_draw_commands);
    MISSING_MEMBER(draw_editor);
    MISSING_MEMBER(get_font_info);
    MISSING_MEMBER(set_draw_layer);
    MISSING_MEMBER(draw_text_editor);
    MISSING_MEMBER(get_text_editor_text);
    MISSING_MEMBER(set_text_editor_text);
    MISSING_MEMBER(focus_text_editor);
    MISSING_MEMBER(update_tab_content);
    MISSING_MEMBER(set_section_visible);
    MISSING_MEMBER(open_custom_page);
    MISSING_MEMBER(close_custom_page);
    MISSING_MEMBER(get_visible_items);
    MISSING_MEMBER(is_menu_open);
    MISSING_MEMBER(draw_text_utf8);
    MISSING_MEMBER(draw_text_wide);
    MISSING_MEMBER(refresh);
    MISSING_MEMBER(set_item_callbacks);
    MISSING_MEMBER(set_overlay_layer);
    MISSING_MEMBER(show_dialog);
    MISSING_MEMBER(close_dialog);
    MISSING_MEMBER(set_tab_actions);
    MISSING_MEMBER(set_tab_managed);
    MISSING_MEMBER(set_item_presentation);
    MISSING_MEMBER(set_item_icon);
    MISSING_MEMBER(set_table_cell_styles);
    MISSING_MEMBER(copy_active_language);
    MISSING_MEMBER(overlay_state);
    MISSING_MEMBER(copy_game_font);
    MISSING_MEMBER(game_font_revision);
    MISSING_MEMBER(enable_host_persistence);
    MISSING_MEMBER(get_stored_value);
    MISSING_MEMBER(set_item_chart);
    MISSING_MEMBER(push_chart_sample);
    MISSING_MEMBER(show_toast);
    MISSING_MEMBER(cancel_toast);
    MISSING_MEMBER(set_hotkey_listener);
    MISSING_MEMBER(set_hotkey_enabled);
    MISSING_MEMBER(audio_is_available);
    MISSING_MEMBER(play_ui_sound);
    MISSING_MEMBER(play_ui_event);
    MISSING_MEMBER(ui_sound_event_name);
    MISSING_MEMBER(update_toast);
    MISSING_MEMBER(dismiss_toast);
    MISSING_MEMBER(set_item_tooltip);
    MISSING_MEMBER(show_knowledge_popup);
    MISSING_MEMBER(set_item_radial);
    MISSING_MEMBER(show_input_dialog);
    MISSING_MEMBER(show_multiline_input_dialog);
    MISSING_MEMBER(open_custom_page_ex);
    MISSING_MEMBER(is_mod_enabled);
    MISSING_MEMBER(set_enabled_listener);
    MISSING_MEMBER(set_discard_callback);
    MISSING_MEMBER(set_item_radial_options);
    MISSING_MEMBER(set_item_radial_state);
    MISSING_MEMBER(scroll_tab);
    MISSING_MEMBER(get_tab_scroll);
    MISSING_MEMBER(configure_mod_log);
    MISSING_MEMBER(log_mod_message);
    MISSING_MEMBER(flush_mod_log);
    MISSING_MEMBER(copy_mod_log_path);
    MISSING_MEMBER(scan_module_info);
    MISSING_MEMBER(scan_pattern);
    MISSING_MEMBER(scan_resolve);
    MISSING_MEMBER(scan_rtti_vtable);
    MISSING_MEMBER(install_hook);
    MISSING_MEMBER(install_hooks);
    MISSING_MEMBER(install_export_hook);
    MISSING_MEMBER(install_rtti_vtable_hook);
    MISSING_MEMBER(scan_and_install_hook);
    MISSING_MEMBER(enable_hook);
    MISSING_MEMBER(disable_hook);
    MISSING_MEMBER(set_hooks_enabled);
    MISSING_MEMBER(set_hook_priority);
    MISSING_MEMBER(remove_hook);
    MISSING_MEMBER(remove_mod_hooks);
    MISSING_MEMBER(get_hook_info);
    MISSING_MEMBER(list_target_hooks);
    MISSING_MEMBER(inspect_target_detour);
    MISSING_MEMBER(list_mod_hooks);
    MISSING_MEMBER(get_hook_diagnostics);
    MISSING_MEMBER(get_overlay_frame_info);
    MISSING_MEMBER(get_mod_data_dir);
    MISSING_MEMBER(get_mod_file_path);
    MISSING_MEMBER(file_open);
    MISSING_MEMBER(file_read);
    MISSING_MEMBER(file_write);
    MISSING_MEMBER(file_seek);
    MISSING_MEMBER(file_size);
    MISSING_MEMBER(file_flush);
    MISSING_MEMBER(file_close);
    MISSING_MEMBER(file_replace);
    MISSING_MEMBER(file_delete);
    MISSING_MEMBER(file_exists);
    MISSING_MEMBER(file_import_legacy);
    MISSING_MEMBER(file_copy);
    MISSING_MEMBER(ini_parse);
    MISSING_MEMBER(ini_release);
    MISSING_MEMBER(ini_get);
    MISSING_MEMBER(ini_visit);
    MISSING_MEMBER(ini_set);
    MISSING_MEMBER(ini_append);
    MISSING_MEMBER(ini_copy_text);
    MISSING_MEMBER(ini_update);
    MISSING_MEMBER(memory_is_readable);
    MISSING_MEMBER(memory_is_executable);
    MISSING_MEMBER(read_mod_log);
    MISSING_MEMBER(visit_mod_logs);
    MISSING_MEMBER(read_key_down);
    MISSING_MEMBER(read_gamepad);
    MISSING_MEMBER(memory_query);
    MISSING_MEMBER(memory_read);
    MISSING_MEMBER(windows_hook_install);
    MISSING_MEMBER(windows_hook_remove);
    MISSING_MEMBER(scan_imports);
    MISSING_MEMBER(prepare_hook_memory);
    MISSING_MEMBER(get_overlay_backend);
    MISSING_MEMBER(report_save_failure);
#undef MISSING_MEMBER
    // 每个历史前缀只校验所覆盖的字段，尾部清零；显式模块的启停操作只使用其返回表。
    // Historical prefixes validate covered fields and clear the tail; explicit modules use only enable operations from their returned table.
    for (uint32_t size = 200; size <= sizeof(source); size += 8) {
        auto prefix = source; prefix.struct_size = size;
        configure(&prefix, 5);
        API_EXPECT(client.Connect(fixture.module) && client.Api().struct_size == size);
        API_EXPECT(client.HasEnableSwitch() == (size >= 448));
        API_EXPECT(client.Api().get_overlay_backend == (size >= 968 ? source.get_overlay_backend : nullptr));
        if (size < 968) API_EXPECT(client.GetOverlayBackend() == CRIMSON_OVERLAY_BACKEND_UNKNOWN);
        API_EXPECT(client.Api().file_copy == (size >= 800 ? source.file_copy : nullptr));
        API_EXPECT(client.Api().ini_update == (size >= 864 ? source.ini_update : nullptr));
        API_EXPECT(client.Api().prepare_hook_memory == (size >= 960 ? source.prepare_hook_memory : nullptr));
        API_EXPECT(CRIMSON_API_HAS(client.Api(), report_save_failure) == (size >= 992));
    }
    auto selected = source;
    selected.is_mod_enabled = [](const char*) -> int { return 0; };
    selected.set_enabled_listener = [](const char*, CrimsonModEnabledChangedFn, void*, uint32_t flags) -> int { return flags == 1; };
    selected.get_overlay_backend = [] { return CRIMSON_OVERLAY_BACKEND_DIRECT_COMPOSITION; };
    configure(&selected, 5);
    API_EXPECT(client.Connect(fixture.module) && client.HasEnableSwitch());
    API_EXPECT(client.GetOverlayBackend() == CRIMSON_OVERLAY_BACKEND_DIRECT_COMPOSITION);
    crimson::Mod selectedMod(client, "selected_host");
    API_EXPECT(!selectedMod.IsEnabled() && selectedMod.SetEnabledListener(nullptr, nullptr, 1));
    API_EXPECT(!selectedMod.SetEnabledListener(nullptr, nullptr, 0));
    configure(&source, 5);
    API_EXPECT(client.Connect(fixture.module));
    API_EXPECT(client.HasHotkeys() && client.HasAudio());
    API_EXPECT(client.Api().show_toast && client.Api().set_item_chart && client.Api().copy_game_font);
    for (const auto mode : {6,8}) {
        configure(&source,mode);
        API_EXPECT(client.Connect(fixture.module) && !client.HasHotkeys() && !client.HasAudio());
        API_EXPECT(client.Api().struct_size==CRIMSON_MOD_MENU_API_V1_BASE_SIZE);
        API_EXPECT(!client.Api().show_toast && !client.Api().ui_sound_event_name && !client.Api().dismiss_toast);
        crimson::Mod oldMod(client,"old_host");
        API_EXPECT(!client.HasEnableSwitch() && oldMod.IsEnabled() && !oldMod.SetEnabledListener(nullptr, nullptr));
        API_EXPECT(!oldMod.SetDiscardCallback(nullptr));

        // 旧版宿主仍可正常保存。若回调抛出异常，SDK 会记录错误，但旧版宿主无法获知失败。
        // A v1 host without report_save_failure still supports ordinary saves.
        // The SDK records a callback exception even though the old host cannot see it.
        API_EXPECT(!CRIMSON_API_HAS(client.Api(), report_save_failure));
        auto& registry = cmm::ModRegistry::Instance();
        const auto index = registry.GetModCount();
        int saves = 0;
        crimson::App app("legacy_save", "Legacy save");
        app.OnSave([&] { if (++saves == 2) throw std::runtime_error("legacy save failed"); });
        API_EXPECT(app.Start(fixture.module));
        API_EXPECT(registry.SaveMod(index, "legacy_save") && saves == 1 && !app.HasCallbackError());
        API_EXPECT(registry.SaveMod(index, "legacy_save") && saves == 2 && app.HasCallbackError());
        app.Stop();
        API_EXPECT(registry.GetModCount() == index);
        CrimsonToast toast=CrimsonToastDefaults(); toast.message="unavailable";
        API_EXPECT(!oldMod.ShowToast(toast) && !oldMod.EnableHostPersistence() && !oldMod.UpdateToast(1,toast) && !oldMod.DismissToast(1));
    }
    for (const auto mode : {7,9}) {
        configure(&source,mode);
        API_EXPECT(!client.Connect(fixture.module) && !client);
    }
    configure(&source,5);
    API_EXPECT(client.Connect(fixture.module));
    crimson::Mod mod(client, "api_retry");
    API_EXPECT(mod.Register() && mod.Unregister());
    std::printf("[PASS] TestApiClientNegotiation\n");
    return 0;
}

// 游戏画面声明：宿主给不出画面时，注册与批量两条路线都必须拒绝，并且只留一行日志。
// Game-frame declaration: when the host cannot supply a frame, both the registration and the batch route
// must refuse, and only one log line may be written.
int TestGameFrameDeclaration() {
    auto& registry = cmm::ModRegistry::Instance();
    crimson::Client client;
    API_EXPECT(client.Connect());
    crimson::Mod mod(client, "game_frame_probe");
    CrimsonModRegistration registration{};
    API_EXPECT(mod.Register(registration));
    auto& api = client.Api();

    const CrimsonDrawLayer draw = GameFrameLayer();
    CrimsonDrawCommand commands[2]{};
    CrimsonDrawPaint paint{};
    CrimsonLayerEffect effect{};
    GameFrameLayerCommands(commands, paint, effect);
    int appended = 0;
    const auto sink = cmm::api::DrawSink{&appended, [](void* context, const CrimsonDrawCommand*, uint32_t count) {
        *static_cast<int*>(context) += static_cast<int>(count);
        return true;
    }};

    // 注册路线：声明后设置调用被拒，图层不进入注册表，计数加一并留下唯一一行日志。
    // Registration route: the setting call is refused, the layer never enters the registry, the refusal is
    // counted and the single log line is written.
    cmm::api::gameFrameBackendOverride.store(CRIMSON_OVERLAY_BACKEND_DIRECT_COMPOSITION);
    ResetGameFrameCounters();
    API_EXPECT(api.set_draw_layer("game_frame_probe", "declared", &draw) == 0);
    auto counters = ReadGameFrameCounters();
    API_EXPECT(counters.refusals == 1 && counters.logEntries == 1 && counters.loggedFlag);
    API_EXPECT(registry.OverlayState("game_frame_probe", "declared") == 0);
    // 第二次只增加计数，不再写第二行日志。
    // A second attempt only raises the count and writes no second line.
    API_EXPECT(api.set_draw_layer("game_frame_probe", "declared", &draw) == 0);
    counters = ReadGameFrameCounters();
    API_EXPECT(counters.refusals == 2 && counters.logEntries == 1 && counters.loggedFlag);

    // 批量路线：声明游戏画面的图层把整批命令拦下，绘制接收器一次都没收到命令。
    // Batch route: a layer that declares the game frame stops the whole batch, so the drawing sink receives
    // nothing.
    {
        const cmm::api::GpuDrawScope scope(sink);
        API_EXPECT(api.submit_draw_commands(commands, 2) == 0);
        API_EXPECT(appended == 0);
        // 批量路线与注册路线共用同一个拒绝辅助函数，因此计数是累计的：注册路线留下 2，这里第一次拒绝到 3。
        // 日志仍然只有一行，这正是跨路线要验证的性质，所以此处刻意不清零计数器。
        // The batch route shares the same refusal helper as the registration route, so the count is cumulative:
        // the registration route left 2 and this first refusal makes 3. The log is still a single line, which is
        // exactly the cross-route property under test, so the counters are deliberately not reset here.
        counters = ReadGameFrameCounters();
        API_EXPECT(counters.refusals == 3 && counters.logEntries == 1);
        // 对照：同一图层不声明游戏画面时整批通过，证明拒绝只来自声明本身。
        // Control: the same layer without the declaration passes, proving the refusal comes from the
        // declaration alone.
        effect.include_game_frame = 0;
        API_EXPECT(api.submit_draw_commands(commands, 2) != 0);
        API_EXPECT(appended == 2);
        // 对照组不声明游戏画面，校验在读取辅助函数之前就短路，计数不动。
        // The control declares no game frame, so validation short-circuits before the helper and the count holds.
        counters = ReadGameFrameCounters();
        API_EXPECT(counters.refusals == 3 && counters.logEntries == 1);
        effect.include_game_frame = 1;
        appended = 0;
        API_EXPECT(api.submit_draw_commands(commands, 2) == 0 && appended == 0);
    }
    // 两条路线共用拒绝辅助函数，所以注册路线的 2 加批量路线的两次拒绝等于 4，而整份用例自始至终只有一行日志。
    // Both routes share the refusal helper, so the registration route's 2 plus the batch route's two refusals makes
    // 4, and the whole case still produces exactly one log line.
    counters = ReadGameFrameCounters();
    API_EXPECT(counters.refusals == 4 && counters.logEntries == 1 && counters.loggedFlag);

    // Present 后端：宿主仍未把交换链拷贝接到图层采样器，因此两条路线今天同样拒绝；
    // 采样器接通后，这里应改为成功并且计数归零，这也是该用例唯一需要改动的地方。
    // Present backend: the host still has no swap-chain copy wired to the layer sampler, so both routes
    // refuse today. Once the sampler is connected this case becomes a success with the counters left at
    // zero, and that is the only edit this case needs.
    cmm::api::gameFrameBackendOverride.store(CRIMSON_OVERLAY_BACKEND_PRESENT);
    ResetGameFrameCounters();
    API_EXPECT(api.set_draw_layer("game_frame_probe", "declared", &draw) == 0);
    counters = ReadGameFrameCounters();
    API_EXPECT(counters.refusals == 1 && counters.logEntries == 1 && counters.loggedFlag);
    {
        const cmm::api::GpuDrawScope scope(sink);
        API_EXPECT(api.submit_draw_commands(commands, 2) == 0);
        API_EXPECT(appended == 0);
    }

    // 后端未选定时与缺少画面等价：UNKNOWN 也不能通过。
    // An unselected backend equals a missing frame: UNKNOWN must not pass either.
    cmm::api::gameFrameBackendOverride.store(CRIMSON_OVERLAY_BACKEND_UNKNOWN);
    ResetGameFrameCounters();
    API_EXPECT(api.set_draw_layer("game_frame_probe", "declared", &draw) == 0);
    counters = ReadGameFrameCounters();
    API_EXPECT(counters.refusals == 1 && counters.logEntries == 1);

    cmm::api::gameFrameBackendOverride.store(-1);
    ResetGameFrameCounters();
    API_EXPECT(mod.Unregister());
    std::printf("[PASS] TestGameFrameDeclaration\n");
    return 0;
}

// 畸形滤镜链在公开提交路上的降级（f5200c1 落地语义）：越界 edge 使整条链作废（filter_count 清零、两条命令照常
// 送达接收器），合法 edge 原样穿透以证明降级只来自畸形字段，超过 CRIMSON_MAX_LAYER_FILTERS 的数量在读取任何
// 滤镜之前作废——用单元素数组提交，任何越界读取都会越过借用数组（内存安全断言的伪装形式）。
// Malformed filter chains degrade on the public submission route (landed f5200c1 semantics): an out-of-range edge
// drops the whole chain (filter_count zeroed, both commands still delivered to the sink), a valid edge passes
// through untouched to prove the degrade comes only from the malformed field, and a count past
// CRIMSON_MAX_LAYER_FILTERS is dropped before any filter is read — submitted with a one-element array, any
// out-of-bounds read would run past the borrowed array (the memory-safety assertion in disguise).
// 用例作者：单元测试移植负责人。gfx-api-audit 描述了这三个块并准备了现成文本，但他的报告在本会话中不可见，
// 因此本函数按 f5200c1 落地实现逐条核对后重写，署名记在移植负责人名下，不冒用他的文本。
// Authorship: the unit-test porting owner. gfx-api-audit described these three blocks and had ready-to-paste
// text, but his report was not reachable from this session, so this function was rewritten and verified line by
// line against the landed f5200c1 implementation; it is credited to the porting owner, not to his text.
int TestMalformedFilterDegrades() {
    crimson::Client client;
    API_EXPECT(client.Connect());
    crimson::Mod mod(client, "filter_degrade_probe");
    CrimsonModRegistration registration{};
    API_EXPECT(mod.Register(registration));
    auto& api = client.Api();

    // 日志断言按原因独立（d5cd89f）：用例前复位，之后每个原因的守卫、总行数与最近原因都可观察。
    // Log assertions are per reason (d5cd89f): reset before the case, then each reason's guard, the total line
    // count and the last reason are observable.
    cmm::api::ResetStateLogs();
    API_EXPECT(cmm::api::stateLogEntries.load() == 0);
    const auto kFilterReason = static_cast<unsigned>(cmm::api::StateLogReason::LayerFiltersMalformed);
    const auto kOtherReason = static_cast<unsigned>(cmm::api::StateLogReason::ResidentImageNoBatch);

    // 与 TestGameFrameDeclaration 相同的两命令图层批次：BEGIN 携带 paint->layer，END 收尾。
    // The same two-command layer batch as TestGameFrameDeclaration: BEGIN carries paint->layer, END closes it.
    CrimsonDrawCommand commands[2]{};
    CrimsonDrawPaint paint{};
    CrimsonLayerEffect effect{};
    GameFrameLayerCommands(commands, paint, effect);
    // 不声明游戏画面：任何拒绝都只可能来自滤镜链本身。
    // No game-frame declaration: any refusal can only come from the filter chain itself.
    effect.include_game_frame = 0;

    // 接收器在同步调用期间检查命令：降级副本只在提交期间有效，因此所有观察都必须在回调里取值。
    // The sink inspects the commands during the synchronous call: the degraded copies live only for the
    // submission, so every observation is taken inside the callback.
    struct Probe {
        int calls = 0;
        uint32_t count = 0;
        const CrimsonDrawCommand* commands = nullptr;
        const CrimsonDrawPaint* paint = nullptr;
        uint32_t filterCount = 0;
        const CrimsonLayerFilter* filters = nullptr;
        float left = 0.0f, right = 0.0f, opacity = 0.0f;
        bool sawBegin = false, sawEnd = false;
    } probe;
    const auto sink = cmm::api::DrawSink{&probe, [](void* context, const CrimsonDrawCommand* delivered, uint32_t count) {
        auto* out = static_cast<Probe*>(context);
        ++out->calls;
        out->count = count;
        out->commands = delivered;
        for (uint32_t i = 0; i < count; ++i) {
            if (delivered[i].kind == CRIMSON_DRAW_LAYER_BEGIN) {
                out->sawBegin = true;
                out->paint = delivered[i].paint;
                if (delivered[i].paint && delivered[i].paint->layer) {
                    out->filterCount = delivered[i].paint->layer->filter_count;
                    out->filters = delivered[i].paint->layer->filters;
                    out->left = delivered[i].paint->layer->left;
                    out->right = delivered[i].paint->layer->right;
                    out->opacity = delivered[i].paint->layer->opacity;
                }
            } else if (delivered[i].kind == CRIMSON_DRAW_LAYER_END) {
                out->sawEnd = true;
            }
        }
        return true;
    }};

    CrimsonLayerFilter filter{};
    filter.struct_size = sizeof(filter);
    filter.kind = CRIMSON_LAYER_BLUR;
    filter.radius = 4.0f;
    filter.quality = 0.5f;

    const cmm::api::GpuDrawScope scope(sink);

    // 块一：越界 edge 降级——整条链作废，filter_count 清零，两条命令照常送达，图层本身保留。
    // Block one: an out-of-range edge degrades — the whole chain is dropped, filter_count is zeroed, both commands
    // are still delivered, and the layer itself is preserved.
    filter.edge = 99; // 越出 [CRIMSON_BLUR_EDGE_CLAMP, CRIMSON_BLUR_EDGE_WRAP]。
                       // Outside [CRIMSON_BLUR_EDGE_CLAMP, CRIMSON_BLUR_EDGE_WRAP].
    effect.filter_count = 1;
    effect.filters = &filter;
    API_EXPECT(api.submit_draw_commands(commands, 2) != 0);
    API_EXPECT(probe.calls == 1 && probe.count == 2 && probe.sawBegin && probe.sawEnd);
    API_EXPECT(probe.filterCount == 0 && probe.filters == nullptr);
    // 降级只摘掉滤镜链：图层的范围与不透明度原样送达。
    // The degrade drops only the chain: the layer's bounds and opacity are delivered unchanged.
    API_EXPECT(probe.left == 0.0f && probe.right == 64.0f && probe.opacity == 1.0f);
    // 宿主在副本上降级，不改调用方借用的结构；接收器拿到的是副本而非原数组。
    // The host degrades a copy and never mutates the caller's borrowed structs; the sink received a copy, not the
    // original array.
    API_EXPECT(probe.commands != commands && probe.paint != &paint);
    API_EXPECT(effect.filter_count == 1 && effect.filters == &filter && filter.edge == 99);
    // 日志：畸形链发出且仅发出一行，原因守卫置位，最近原因正是滤镜链畸形。
    // Log: the malformed chain emits exactly one line, its reason guard is set, and the last reason is the filter
    // chain itself.
    API_EXPECT(cmm::api::stateLogGuard[kFilterReason].load() == 1);
    API_EXPECT(cmm::api::stateLogEntries.load() == 1);
    API_EXPECT(cmm::api::stateLogLastReason.load() == kFilterReason);
    // 同一原因第二次提交不提高计数：守卫已置位，compare_exchange 失败，既不发第二行也不增加计数，命令照常降级送达。
    // A second submission of the same reason raises nothing: the guard is already set, the compare_exchange fails,
    // no second line and no counter increment happen, and the commands still degrade and deliver.
    probe = Probe{};
    API_EXPECT(api.submit_draw_commands(commands, 2) != 0);
    API_EXPECT(probe.calls == 1 && probe.count == 2 && probe.filterCount == 0 && probe.filters == nullptr);
    API_EXPECT(cmm::api::stateLogGuard[kFilterReason].load() == 1);
    API_EXPECT(cmm::api::stateLogEntries.load() == 1);

    // 块二：合法 edge 原样穿透——接收器拿到原数组、原 paint、原图层与原滤镜数组，证明块一的降级只来自畸形字段。
    // Block two: a valid edge passes through untouched — the sink receives the original array, paint, layer and
    // filter array, proving the block-one degrade came only from the malformed field.
    probe = Probe{};
    filter.edge = CRIMSON_BLUR_EDGE_MIRROR;
    API_EXPECT(api.submit_draw_commands(commands, 2) != 0);
    API_EXPECT(probe.calls == 1 && probe.count == 2 && probe.sawBegin && probe.sawEnd);
    API_EXPECT(probe.commands == commands && probe.paint == &paint);
    API_EXPECT(probe.filterCount == 1 && probe.filters == &filter);
    API_EXPECT(filter.edge == CRIMSON_BLUR_EDGE_MIRROR);
    // 合法链不产生日志：总行数仍为 1。
    // A valid chain produces no log: the total line count is still 1.
    API_EXPECT(cmm::api::stateLogEntries.load() == 1);

    // 块三：数量超过上限——在读取任何滤镜之前整条链作废。filters 只指向单元素数组，而声明数量为上限加一；
    // 宿主先把数量与上限比较、再碰 filters 指针，因此调用方声称的数量永远不能让宿主越过借用数组读取
    // （在 ASAN 或防护页下，任何这样的读取都会立即暴露）。
    // Block three: a count past the cap — the whole chain is dropped before any filter is read. filters points at a
    // one-element array while the declared count is the cap plus one; the host compares the count with the cap
    // before touching the filters pointer, so a caller-claimed count can never walk the host past the borrowed
    // array (under ASAN or a guard page any such read would show immediately).
    probe = Probe{};
    CrimsonLayerFilter lone{};
    lone.struct_size = sizeof(lone);
    lone.kind = CRIMSON_LAYER_BLUR;
    lone.radius = 4.0f;
    lone.quality = 0.5f;
    lone.edge = CRIMSON_BLUR_EDGE_MIRROR;
    effect.filter_count = CRIMSON_MAX_LAYER_FILTERS + 1;
    effect.filters = &lone;
    API_EXPECT(api.submit_draw_commands(commands, 2) != 0);
    API_EXPECT(probe.calls == 1 && probe.count == 2 && probe.sawBegin && probe.sawEnd);
    API_EXPECT(probe.filterCount == 0 && probe.filters == nullptr);
    API_EXPECT(effect.filter_count == CRIMSON_MAX_LAYER_FILTERS + 1 && effect.filters == &lone);
    API_EXPECT(lone.struct_size == sizeof(lone) && lone.edge == CRIMSON_BLUR_EDGE_MIRROR);
    // 同一原因的再次命中（超过上限）也不增加计数；另一个原因的守卫仍为零——这正是防护“全进程共用一个标志”
    // 这类回归的断言：一个原因的一行绝不能置位另一个原因的守卫，总行数也证明没有别的原因发声。
    // Another hit of the same reason (past the cap) raises nothing either; a different reason's guard is still
    // zero — the actual regression assertion for the "one flag shared by the whole process" bug class: one
    // reason's line must never set another reason's guard, and the total count proves no other reason spoke.
    API_EXPECT(cmm::api::stateLogGuard[kFilterReason].load() == 1);
    API_EXPECT(cmm::api::stateLogEntries.load() == 1);
    API_EXPECT(cmm::api::stateLogGuard[kOtherReason].load() == 0);

    // 日志契约已在以上各块断言（d5cd89f 的每原因守卫与计数）：畸形链一行且仅一行，合法链无声，另一原因守卫不变。
    // The log contract is asserted in the blocks above (d5cd89f per-reason guards and counters): one line and only
    // one for the malformed chain, silence for the valid chain, another reason's guard untouched.
    API_EXPECT(mod.Unregister());
    std::printf("[PASS] TestMalformedFilterDegrades\n");
    return 0;
}

namespace {

using cmm::rendering::GpuDrawBatch;

// 像素比较：预乘 BGRA，允许 ±1 的取整差。
// Pixel comparison in premultiplied BGRA with a ±1 rounding tolerance.
bool PixelNear(const std::uint8_t* pixel, int blue, int green, int red, int alpha) {
    return std::abs(int(pixel[0]) - blue) <= 1 && std::abs(int(pixel[1]) - green) <= 1 &&
           std::abs(int(pixel[2]) - red) <= 1 && std::abs(int(pixel[3]) - alpha) <= 1;
}

// 采样并打印实际像素，失败时无需重新构建即可诊断。
// Sample and print the actual pixel, so a failure is diagnosable without a rebuild cycle.
bool SamplePrinted(cmm::test::HeadlessTarget& target, unsigned x, unsigned y, std::uint8_t out[4],
                   const char* what) {
    if (!target.Sample(x, y, out)) return false;
    std::printf("[PIXEL] %s (%u,%u) bgra=%u,%u,%u,%u\n", what, x, y, out[0], out[1], out[2], out[3]);
    return true;
}

CrimsonDrawCommand FillRect(float left, float top, float right, float bottom, CrimsonColorRGBA color) {
    CrimsonDrawCommand command{};
    command.kind = CRIMSON_DRAW_FILL_RECT;
    command.left = left;
    command.top = top;
    command.right = right;
    command.bottom = bottom;
    command.color = color;
    return command;
}

// 图层命令：paint 携带图层描述，滤镜链在同步提交期间借用。
// A layer command: the paint carries the layer descriptor and the filter chain is borrowed during submission.
void SetLayer(CrimsonDrawCommand& command, CrimsonDrawPaint& paint, CrimsonLayerEffect& layer,
              const CrimsonLayerFilter* filters, unsigned filterCount, float left, float top, float right,
              float bottom, float opacity) {
    layer = {};
    layer.struct_size = sizeof(layer);
    layer.left = left;
    layer.top = top;
    layer.right = right;
    layer.bottom = bottom;
    layer.opacity = opacity;
    layer.filter_count = filterCount;
    layer.filters = filters;
    paint = {};
    paint.struct_size = sizeof(paint);
    paint.layer = &layer;
    command = {};
    command.kind = CRIMSON_DRAW_LAYER_BEGIN;
    command.left = left;
    command.top = top;
    command.right = right;
    command.bottom = bottom;
    command.paint = &paint;
}

} // namespace

// 近期落地的绘制能力：已知背景上的混合模式、双色渐变与形状渐变、裁剪进入与弹出、带滤镜与不带滤镜的
// 图层路径，以及带逐顶点颜色的 mesh。断言只读录制出来的实例列表与采样像素，不读内部对象。
// Recently landed drawing capabilities: blend modes over a known background, the two-stop gradient and the
// shape gradient, clip entry and pop, the layer path with and without filters, and a mesh with per-vertex
// colour. Assertions read the recorded instance list and sampled pixels only, never internal objects.
int TestDrawStateRecords() {
    // 混合模式：录制侧核对模式落在本条命令新发射的实例上，像素侧与预乘加色公式对齐。
    // Blend modes: check the mode carried by this command's new instances while recording, then compare
    // pixels with the premultiplied additive formula.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CrimsonDrawPaint additive{};
        additive.struct_size = sizeof(additive);
        additive.blend_mode = CRIMSON_BLEND_ADD;
        const CrimsonDrawCommand commands[] = {
            FillRect(0.0f, 0.0f, 8.0f, 8.0f, CrimsonColorRGBA{0, 0, 128, 255}),
            FillRect(0.0f, 0.0f, 8.0f, 8.0f, CrimsonColorRGBA{0, 32, 0, 128}),
        };
        CrimsonDrawCommand glow = commands[1];
        glow.paint = &additive;
        const CrimsonDrawCommand pair[] = {commands[0], glow};
        API_EXPECT(batch.Append(pair, 2) && batch.AcceptedAll());
        API_EXPECT(batch.Instances().size() == 2);
        API_EXPECT(batch.Instances()[0].params[3] == 0.0f && batch.Instances()[1].params[3] == 3.0f);
        // 录制的实例保存直通颜色，预乘发生在着色器输出（cmm_gpu_draw.cpp 的 float4(color.rgb * color.a, color.a)），
        // 因此绿色记录为 32/255 而不是预乘后的 16/255。
        // Recorded instances hold straight colour and premultiplication happens at shader output, so the green
        // channel is recorded as 32/255 rather than the premultiplied 16/255.
        API_EXPECT(cmm::test::Near(batch.Instances()[1].color[1], 32.0f / 255.0f));
        cmm::test::HeadlessTarget target;
        target.Resize(8, 8);
        std::uint8_t pixel[4]{};
        API_EXPECT(target.Draw(batch) && SamplePrinted(target, 4, 4, pixel, "additive over known background"));
        // 命令颜色是直通 alpha，混合在预乘值上进行：源绿 32 在 alpha 128/255 下预乘为 32*128/255 = 16，
        // 再与目标的绿色 0 相加；蓝色保持 128，alpha 相加后收敛到 255。
        // Command colours are straight alpha and blending runs on premultiplied values: the source green 32 at
        // alpha 128/255 premultiplies to 32*128/255 = 16 and adds to the destination's 0; blue stays 128 and the
        // summed alpha saturates at 255.
        API_EXPECT(PixelNear(pixel, 128, 16, 0, 255));
    }

    // 双色渐变：一条命令录成一个 kind 5 实例，两个色标分别落在 color 与 texture 里。
    // Two-stop gradient: one command records one kind 5 instance, with the two stops in color and texture.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CrimsonDrawCommand gradient{};
        gradient.kind = CRIMSON_DRAW_FILL_RECT_GRADIENT;
        gradient.left = 0.0f;
        gradient.top = 0.0f;
        gradient.right = 16.0f;
        gradient.bottom = 8.0f;
        gradient.color = CrimsonColorRGBA{255, 0, 0, 255};
        gradient.color_secondary = CrimsonColorRGBA{0, 0, 255, 255};
        API_EXPECT(batch.Append(&gradient, 1) && batch.AcceptedAll());
        API_EXPECT(batch.Instances().size() == 1);
        const auto& instance = batch.Instances().front();
        API_EXPECT(instance.params[0] == 5.0f && instance.params[2] == 0.0f);
        API_EXPECT(cmm::test::Near(instance.color[0], 1.0f) && cmm::test::Near(instance.color[3], 1.0f));
        API_EXPECT(cmm::test::Near(instance.texture[2], 1.0f) && cmm::test::Near(instance.texture[0], 0.0f));
        cmm::test::HeadlessTarget target;
        target.Resize(16, 8);
        std::uint8_t left[4]{}, middle[4]{}, right[4]{};
        API_EXPECT(target.Draw(batch));
        API_EXPECT(SamplePrinted(target, 1, 4, left, "gradient left") &&
                   SamplePrinted(target, 8, 4, middle, "gradient middle") &&
                   SamplePrinted(target, 14, 4, right, "gradient right"));
        API_EXPECT(left[2] > middle[2] && middle[2] > right[2]);
        API_EXPECT(left[0] < middle[0] && middle[0] < right[0]);
        API_EXPECT(middle[2] >= 100 && middle[2] <= 160 && middle[0] >= 100 && middle[0] <= 160);
        // 垂直渐变只换轴向，颜色与实例形状不变。
        // The vertical gradient only swaps the axis; colour and instance shape stay the same.
        gradient.gradient_vertical = 1.0f;
        batch.Begin(nullptr);
        API_EXPECT(batch.Append(&gradient, 1) && batch.Instances().size() == 1);
        API_EXPECT(batch.Instances().front().params[2] == 1.0f);
    }

    // 形状渐变：paint 打开两色渐变后，填充椭圆的实例带上端点色、包围盒与渐变模式。
    // 参考光栅器已实现形状渐变分支，但这一条仍只核对录制结果，像素级对比由无头渲染用例覆盖。
    // Shape gradient: with the two-stop gradient enabled in paint, the filled ellipse's instance carries the
    // second stop, the gradient box and the mode. The reference rasterizer now implements the shape-gradient
    // branch, but this case still checks the recording only; pixel-level comparison lives in the headless
    // render cases.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CrimsonDrawPaint paint{};
        paint.struct_size = sizeof(paint);
        paint.gradient_enabled = 1;
        paint.gradient_mode = CRIMSON_GRADIENT_LINEAR;
        paint.gradient_tiling = CRIMSON_GRADIENT_REPEAT;
        paint.gradient_repeat_scale = 2.0f;
        CrimsonDrawCommand ellipse{};
        ellipse.kind = CRIMSON_DRAW_FILL_ELLIPSE;
        ellipse.left = 8.0f;
        ellipse.top = 8.0f;
        ellipse.right = 40.0f;
        ellipse.bottom = 40.0f;
        ellipse.color = CrimsonColorRGBA{255, 255, 255, 255};
        ellipse.color_secondary = CrimsonColorRGBA{0, 0, 0, 255};
        ellipse.paint = &paint;
        API_EXPECT(batch.Append(&ellipse, 1) && batch.AcceptedAll());
        API_EXPECT(batch.Instances().size() == 1);
        const auto& instance = batch.Instances().front();
        API_EXPECT(instance.params[0] == 1.0f);
        API_EXPECT(instance.gradientEnabled == 1);
        API_EXPECT(cmm::test::Near(instance.gradientBounds[0], 8.0f) &&
                   cmm::test::Near(instance.gradientBounds[3], 40.0f));
        API_EXPECT(cmm::test::Near(instance.color2[0], 0.0f) && cmm::test::Near(instance.color2[3], 1.0f));
        API_EXPECT(cmm::test::Near(instance.uvBasis[0], 1.0f));
        API_EXPECT(cmm::test::Near(instance.gradientScale, 2.0f));
        // 形状以外的类型不接受形状渐变：整批拒绝，没有实例留下。
        // Kinds outside the shape set refuse the shape gradient: the whole batch is rejected and no instance
        // stays behind.
        GpuDrawBatch textBatch;
        textBatch.Begin(nullptr);
        CrimsonDrawCommand text{};
        text.kind = CRIMSON_DRAW_TEXT_UTF8;
        text.left = 0.0f;
        text.top = 0.0f;
        text.right = 32.0f;
        text.bottom = 32.0f;
        text.utf8 = "gradient text";
        text.color = CrimsonColorRGBA{255, 255, 255, 255};
        text.paint = &paint;
        API_EXPECT(!textBatch.Append(&text, 1) && !textBatch.AcceptedAll() && textBatch.Instances().empty());
    }

    // 裁剪进入与弹出：进入时实例带上裁剪框，弹出后回到不裁剪；椭圆裁剪额外占用一个描述符。
    // Clip entry and pop: an instance carries the clip box while the clip is pushed and returns to unclipped
    // after the pop; an ellipse clip also spends one descriptor.
    {
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        CrimsonDrawCommand commands[4]{};
        commands[0].kind = CRIMSON_DRAW_STATE_CLIP;
        commands[0].left = 4.0f;
        commands[0].top = 4.0f;
        commands[0].right = 60.0f;
        commands[0].bottom = 60.0f;
        commands[1] = FillRect(0.0f, 0.0f, 64.0f, 64.0f, CrimsonColorRGBA{255, 255, 255, 255});
        commands[2].kind = CRIMSON_DRAW_STATE_POP;
        commands[3] = FillRect(0.0f, 0.0f, 8.0f, 8.0f, CrimsonColorRGBA{255, 255, 255, 255});
        API_EXPECT(batch.Append(commands, 4) && batch.AcceptedAll());
        API_EXPECT(batch.Instances().size() == 2);
        const auto& clipped = batch.Instances()[0];
        const auto& unclipped = batch.Instances()[1];
        API_EXPECT(cmm::test::Near(clipped.clip[0], 4.0f) && cmm::test::Near(clipped.clip[2], 60.0f));
        API_EXPECT(unclipped.clip[0] == 0.0f && unclipped.clip[2] == 0.0f);
        API_EXPECT(clipped.clipDescriptorCount == 0 && unclipped.clipDescriptorCount == 0);
        cmm::test::HeadlessTarget target;
        target.Resize(64, 64);
        std::uint8_t pixel[4]{};
        API_EXPECT(target.Draw(batch));
        API_EXPECT(SamplePrinted(target, 30, 30, pixel, "clip inside") && pixel[3] == 255);
        API_EXPECT(SamplePrinted(target, 62, 62, pixel, "clip outside") && pixel[3] == 0);
        API_EXPECT(SamplePrinted(target, 2, 2, pixel, "clip popped") && pixel[3] == 255);

        // 嵌套：矩形裁剪之后进入椭圆裁剪，矩形交集与唯一描述符都落在实例上。
        // Nesting: an ellipse clip inside a rectangle clip leaves the intersection and the single descriptor
        // on the instance.
        GpuDrawBatch nested;
        nested.Begin(nullptr);
        CrimsonDrawCommand nestedCommands[3]{};
        nestedCommands[0].kind = CRIMSON_DRAW_STATE_CLIP;
        nestedCommands[0].left = 4.0f;
        nestedCommands[0].top = 4.0f;
        nestedCommands[0].right = 60.0f;
        nestedCommands[0].bottom = 60.0f;
        nestedCommands[1].kind = CRIMSON_DRAW_STATE_CLIP_ELLIPSE;
        nestedCommands[1].left = 8.0f;
        nestedCommands[1].top = 8.0f;
        nestedCommands[1].right = 56.0f;
        nestedCommands[1].bottom = 56.0f;
        nestedCommands[2] = FillRect(0.0f, 0.0f, 64.0f, 64.0f, CrimsonColorRGBA{255, 255, 255, 255});
        API_EXPECT(nested.Append(nestedCommands, 3) && nested.Instances().size() == 1);
        API_EXPECT(nested.Instances()[0].clipDescriptorCount == 1);
        API_EXPECT(cmm::test::Near(nested.Instances()[0].clip[0], 8.0f) &&
                   cmm::test::Near(nested.Instances()[0].clip[3], 56.0f));
        API_EXPECT(nested.ClipDescriptors().size() == 1 && nested.ClipDescriptors()[0].kind == 1);
        // 两次弹出清空裁剪栈，之后的绘制回到不裁剪。
        // Two pops empty the clip stack, so the drawing that follows returns to unclipped.
        CrimsonDrawCommand extraPop[3]{};
        extraPop[0].kind = CRIMSON_DRAW_STATE_POP;
        extraPop[1].kind = CRIMSON_DRAW_STATE_POP;
        extraPop[2] = FillRect(0.0f, 0.0f, 64.0f, 64.0f, CrimsonColorRGBA{255, 255, 255, 255});
        API_EXPECT(nested.Append(extraPop, 3));
        API_EXPECT(nested.Instances().back().clip[0] == 0.0f && nested.Instances().back().clip[2] == 0.0f);
    }

    // 图层路径：不带滤镜的图层只记录范围与不透明度，带滤镜的图层把滤镜链一起录下来；
    // 参考光栅器按同一份滤镜链把覆盖扩散到内容框之外，没有滤镜时内容框外保持空白。
    // The layer path: an unfiltered layer records its bounds and opacity, a filtered layer records the filter
    // chain too. The reference rasterizer spreads coverage beyond the content box along that chain, while the
    // unfiltered case stays empty outside the content.
    {
        GpuDrawBatch plain;
        plain.Begin(nullptr);
        CrimsonDrawCommand begin{};
        CrimsonDrawPaint plainPaint{};
        CrimsonLayerEffect plainLayer{};
        SetLayer(begin, plainPaint, plainLayer, nullptr, 0, 8.0f, 8.0f, 24.0f, 24.0f, 0.5f);
        CrimsonDrawCommand content = FillRect(12.0f, 12.0f, 20.0f, 20.0f, CrimsonColorRGBA{255, 255, 255, 255});
        CrimsonDrawCommand end{};
        end.kind = CRIMSON_DRAW_LAYER_END;
        const CrimsonDrawCommand plainCommands[] = {begin, content, end};
        API_EXPECT(plain.Append(plainCommands, 3) && plain.AcceptedAll());
        // 每层记录两条操作：LAYER_BEGIN 与 LAYER_END 各一条，BEGIN 上回填 endOperationIndex 与 endInstanceIndex。
        // One layer records two operations, one for LAYER_BEGIN and one for LAYER_END, with the begin operation
        // back-filled with endOperationIndex and endInstanceIndex (cmm_gpu_draw.cpp 的 LAYER_END 分支)。
        API_EXPECT(plain.LayerOperations().size() == 2);
        API_EXPECT(plain.LayerOperations()[0].kind == CRIMSON_DRAW_LAYER_BEGIN &&
                   plain.LayerOperations()[1].kind == CRIMSON_DRAW_LAYER_END);
        API_EXPECT(plain.LayerOperations()[0].endOperationIndex == 1 &&
                   plain.LayerOperations()[0].endInstanceIndex == 1);
        API_EXPECT(plain.LayerOperations()[0].filters.empty());
        API_EXPECT(cmm::test::Near(plain.LayerOperations()[0].layer.opacity, 0.5f));
        API_EXPECT(plain.LayerOperations()[0].layer.include_game_frame == 0);
        API_EXPECT(plain.Instances().size() == 1);

        GpuDrawBatch filtered;
        filtered.Begin(nullptr);
        CrimsonLayerFilter filters[2]{};
        filters[0].struct_size = sizeof(filters[0]);
        filters[0].kind = CRIMSON_LAYER_BLUR;
        filters[0].radius = 6.0f;
        filters[0].quality = 0.5f;
        filters[0].edge = CRIMSON_BLUR_EDGE_CLAMP;
        filters[1].struct_size = sizeof(filters[1]);
        filters[1].kind = CRIMSON_LAYER_SHADOW;
        filters[1].radius = 3.0f;
        filters[1].offset[0] = 2.0f;
        filters[1].offset[1] = -1.0f;
        filters[1].color = CrimsonColorRGBA{0, 0, 0, 128};
        CrimsonDrawCommand filteredBegin{};
        CrimsonDrawPaint filteredPaint{};
        CrimsonLayerEffect filteredLayer{};
        SetLayer(filteredBegin, filteredPaint, filteredLayer, filters, 2, 8.0f, 8.0f, 24.0f, 24.0f, 1.0f);
        const CrimsonDrawCommand filteredCommands[] = {filteredBegin, content, end};
        API_EXPECT(filtered.Append(filteredCommands, 3) && filtered.AcceptedAll());
        // 同样的两条操作规则：BEGIN 携带滤镜链，END 只标记结束位置。
        // Same two-operation rule: BEGIN carries the filter chain, END only marks the end position.
        API_EXPECT(filtered.LayerOperations().size() == 2);
        API_EXPECT(filtered.LayerOperations()[1].kind == CRIMSON_DRAW_LAYER_END);
        const auto& operations = filtered.LayerOperations().front();
        API_EXPECT(operations.kind == CRIMSON_DRAW_LAYER_BEGIN);
        API_EXPECT(operations.filters.size() == 2 && operations.layer.filter_count == 2);
        API_EXPECT(operations.filters[0].kind == CRIMSON_LAYER_BLUR &&
                   cmm::test::Near(operations.filters[0].radius, 6.0f));
        API_EXPECT(operations.filters[1].kind == CRIMSON_LAYER_SHADOW &&
                   cmm::test::Near(operations.filters[1].offset[0], 2.0f));

        cmm::test::LayerSpec spec;
        spec.first = 0;
        spec.count = 1;
        spec.bounds = {8.0f, 8.0f, 24.0f, 24.0f};
        // 与录制下来的图层取同一不透明度，让像素结果同时核对录制值：内容不透明白 255 乘 0.5 得 127.5，
        // Quantize 四舍五入为 128，四个通道如此。
        // Same opacity as the recorded layer, so the pixels also check the recorded value: opaque white content
        // 255 times 0.5 is 127.5, which Quantize rounds to 128 in all four channels.
        spec.opacity = 0.5f;
        std::uint8_t pixel[4]{};
        cmm::test::HeadlessTarget sharp;
        sharp.Resize(32, 32);
        const std::vector<cmm::test::LayerSpec> plainLayers{spec};
        API_EXPECT(sharp.Draw(plain, plainLayers, nullptr) && sharp.RejectedLayers() == 0);
        API_EXPECT(SamplePrinted(sharp, 10, 16, pixel, "layer unfiltered outside content") && pixel[3] == 0);
        API_EXPECT(SamplePrinted(sharp, 16, 16, pixel, "layer unfiltered inside content") &&
                   PixelNear(pixel, 128, 128, 128, 128));
        cmm::test::LayerSpec blurred = spec;
        blurred.filterCount = 1;
        blurred.filters[0].kind = cmm::test::LayerFilter::Kind::Blur;
        blurred.filters[0].radius = 6.0f;
        cmm::test::HeadlessTarget soft;
        soft.Resize(32, 32);
        const std::vector<cmm::test::LayerSpec> blurredLayers{blurred};
        API_EXPECT(soft.Draw(plain, blurredLayers, nullptr) && soft.RejectedLayers() == 0);
        API_EXPECT(SamplePrinted(soft, 10, 16, pixel, "layer blurred outside content") && pixel[3] > 0);
        API_EXPECT(SamplePrinted(soft, 16, 16, pixel, "layer blurred inside content") && pixel[3] > 0);
    }

    // Mesh：每个三角形录成一个 kind 8 实例，逐顶点颜色落在 color、color1、color2 里。
    // Mesh: each triangle records one kind 8 instance, with the per-vertex colours in color, color1 and color2.
    {
        const std::uint8_t texels[16] = {255, 255, 255, 255, 255, 255, 255, 255,
                                         255, 255, 255, 255, 255, 255, 255, 255};
        const CrimsonDrawMeshVertex vertices[3] = {
            {0.0f, 0.0f, CrimsonColorRGBA{255, 0, 0, 255}, 0.0f, 0.0f},
            {16.0f, 0.0f, CrimsonColorRGBA{0, 255, 0, 255}, 1.0f, 0.0f},
            {0.0f, 16.0f, CrimsonColorRGBA{0, 0, 255, 255}, 0.0f, 1.0f},
        };
        const std::uint32_t indices[3] = {0, 1, 2};
        CrimsonDrawCommand mesh{};
        mesh.kind = CRIMSON_DRAW_MESH;
        mesh.left = 0.0f;
        mesh.top = 0.0f;
        mesh.right = 16.0f;
        mesh.bottom = 16.0f;
        mesh.pixels = texels;
        mesh.pixel_width = 2;
        mesh.pixel_height = 2;
        mesh.stride = 8;
        mesh.byte_count = 16;
        mesh.mesh_vertices = vertices;
        mesh.mesh_vertex_count = 3;
        mesh.mesh_indices = indices;
        mesh.mesh_index_count = 3;
        GpuDrawBatch batch;
        batch.Begin(nullptr);
        API_EXPECT(batch.Append(&mesh, 1) && batch.AcceptedAll());
        API_EXPECT(batch.Instances().size() == 1);
        const auto& instance = batch.Instances().front();
        API_EXPECT(instance.params[0] == 8.0f);
        API_EXPECT(cmm::test::Near(instance.color[0], 1.0f) && cmm::test::Near(instance.color[1], 0.0f));
        API_EXPECT(cmm::test::Near(instance.color1[1], 1.0f) && cmm::test::Near(instance.color1[0], 0.0f));
        API_EXPECT(cmm::test::Near(instance.color2[2], 1.0f) && cmm::test::Near(instance.color2[0], 0.0f));
        cmm::test::HeadlessTarget target;
        target.Resize(16, 16);
        std::uint8_t nearFirst[4]{}, nearSecond[4]{}, nearThird[4]{};
        API_EXPECT(target.Draw(batch));
        API_EXPECT(SamplePrinted(target, 2, 1, nearFirst, "mesh near first vertex") &&
                   SamplePrinted(target, 13, 1, nearSecond, "mesh near second vertex") &&
                   SamplePrinted(target, 1, 13, nearThird, "mesh near third vertex"));
        API_EXPECT(nearFirst[2] > 150 && nearFirst[1] < 60 && nearFirst[0] < 60);
        API_EXPECT(nearSecond[1] > 200 && nearSecond[2] < 60 && nearSecond[0] < 60);
        API_EXPECT(nearThird[0] > 200 && nearThird[2] < 60 && nearThird[1] < 60);
    }

    std::printf("[PASS] TestDrawStateRecords\n");
    return 0;
}

int TestApiOperations() {
    // 公共绘制入口的三个用例在这里串起来：声明拒绝、畸形滤镜降级与录制状态覆盖，共享运行器无需改动。
    // Three public drawing cases chain here — the declaration refusal, the malformed-filter degradation and the
    // recorded-state coverage — so the shared runner needs no edit.
    if (TestGameFrameDeclaration() != 0) return 1;
    if (TestMalformedFilterDegrades() != 0) return 1;
    if (TestDrawStateRecords() != 0) return 1;
    auto& registry = cmm::ModRegistry::Instance();
    registry.Clear();
    crimson::Client client;
    API_EXPECT(client.Connect());
    crimson::Mod mod(client, "api_ops");
    int saves = 0;
    CrimsonModRegistration reg{};
    reg.user_data = &saves;
    reg.on_save_config = [](const CrimsonModConfigEntry*, uint32_t, void* user) {
        ++*static_cast<int*>(user);
        cmm::ModRegistry::Instance().UpdateTabs("api_ops");
    };
    API_EXPECT(mod.Register(reg));
    API_EXPECT(registry.SaveMod(0) && saves == 1);
    API_EXPECT(client.RefreshMods() && mod.Refresh() && mod.Refresh(nullptr, CRIMSON_REFRESH_TABS));
    API_EXPECT(!client.Api().refresh(nullptr, nullptr, CRIMSON_REFRESH_MOD));
    API_EXPECT(!client.Api().refresh("api_ops", "bad", CRIMSON_REFRESH_MOD));
    API_EXPECT(!client.Api().refresh("api_ops", nullptr, static_cast<CrimsonRefreshScope>(99)));
    int draws = 0;
    CrimsonOverlayLayer layer{};
    layer.fields = CRIMSON_OVERLAY_ALL;
    layer.on_render = [](const char*, const CrimsonOverlayRenderContext* frame, void* user) {
        if (frame && !frame->d2d1_render_target && !frame->dwrite_factory && !frame->font_collection)
            ++*static_cast<int*>(user);
    };
    layer.user_data = &draws;
    layer.enabled = 0;
    API_EXPECT(mod.SetOverlay("hud", &layer));
    API_EXPECT(!registry.HasEnabledOverlayLayers());
    API_EXPECT(registry.OverlayState("api_ops", "hud") == 1);
    layer = {};
    layer.fields = CRIMSON_OVERLAY_ENABLED;
    layer.enabled = 1;
    API_EXPECT(mod.SetOverlay("hud", &layer));
    int targetMarker = 0;
    CrimsonOverlayRenderContext frame{};
    frame.d2d1_render_target = &targetMarker;
    frame.dwrite_factory = &targetMarker;
    frame.font_collection = &targetMarker;
    registry.RenderOverlayLayers(frame);
    API_EXPECT(draws == 1);
    API_EXPECT(registry.OverlayState("api_ops", "hud") == 2);

    cmm::test::GfxRecord record;
    record.Attach(64, 64);
    record.Begin();
    OverlayDrawProbe drawProbe{};
    API_EXPECT(registry.RegisterOverlayLayer("api_ops", "gpu_draw_test", "GPU draw test", 0,
                                             &DrawOverlayProbe, &drawProbe));
    CrimsonOverlayRenderContext commandFrame{};
    commandFrame.width = 64.0f;
    commandFrame.height = 64.0f;
    registry.RenderOverlayLayers(commandFrame, &record.surface);
    API_EXPECT(drawProbe.calls == 1 && drawProbe.legacySlotsNull && drawProbe.submitted);
    API_EXPECT(record.Instances().size() == 1 && record.Instances()[0].clipDescriptorCount == 2);
    API_EXPECT(record.surface.ClipDepth() == 0);
    API_EXPECT(registry.UnregisterOverlayLayer("api_ops", "gpu_draw_test"));

    layer.fields = CRIMSON_OVERLAY_ORDER;
    layer.z_order = -12;
    API_EXPECT(mod.SetOverlay("hud", &layer));
    registry.RenderOverlayLayers({});
    // 期望值推导为 3 而不是 2：宿主在帧副本中把三个旧图形槽位清空（cmm_registry.cpp:2939-2942），
    // 所以“三槽位全空”计数器在每次包含已启用 hud 层的渲染中都会递增（首次渲染即便传入 targetMarker
    // 也因宿主清空而计数，上述 draws==1 即证明）；RenderOverlayLayers 对每个已启用层无条件调用回调
    // （2946-2957），而仅含 ORDER/ENABLED 的 SetOverlay 不会替换 render_fn（fields 门控，2737、2749-2758）。
    // 三次渲染依次为：首次旧帧渲染 → 1；中间的 GPU 探针帧渲染（hud 仍启用，回调同样被触发）→ 2；
    // 本次顺序变更渲染 → 3。移植时漏算了中间那次 GPU 探针渲染也会触发 hud 回调。
    // Derived expectation is 3, not 2: the host nulls the three legacy slots in its frame copy
    // (cmm_registry.cpp:2939-2942), so the "all slots null" counter increments on every render that
    // includes the enabled hud layer (the first render counted even though targetMarker was passed,
    // which is what the draws==1 above proves); RenderOverlayLayers invokes every enabled layer
    // unconditionally (2946-2957), and an ORDER/ENABLED-only SetOverlay does not replace render_fn
    // (fields-gated, 2737, 2749-2758). The three renders are: first legacy frame → 1; the intermediate
    // GPU-probe frame (hud still enabled, its callback fires too) → 2; this order-change render → 3.
    // The port forgot that the intermediate GPU-probe render also fires the hud callback.
    std::printf("[API] draws=%d after the order-change render (derived expectation 3)\n", draws);
    API_EXPECT(draws == 3);
    API_EXPECT(!mod.SetOverlay("missing", &layer));
    API_EXPECT(mod.SetOverlay("hud", nullptr) && !registry.HasEnabledOverlayLayers());
    API_EXPECT(registry.OverlayState("api_ops", "hud") == 0);
    CrimsonItemCallbacks callbacks{};
    callbacks.on_button = [](const char*, const char*, void*) {};
    callbacks.on_activated = [](const char*, const char*, const char*, void*) {};
    API_EXPECT(mod.SetItemCallbacks("button", &callbacks));
    API_EXPECT(mod.SetItemCallbacks("button", nullptr));
    API_EXPECT(mod.Unregister());
    API_EXPECT(!mod.SetItemCallbacks("button", &callbacks));
    API_EXPECT(TestGameFrameDeclaration() == 0);
    registry.Clear();
    std::printf("[PASS] TestApiOperations\n");
    return 0;
}
