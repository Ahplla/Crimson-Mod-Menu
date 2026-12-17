// 覆盖版本边界、客户端重试和合并后的真实业务操作。
// Cover version boundaries, client retry and consolidated business operations.
#include "crimson_mod_menu.hpp"
#include "test_api_access.h"
#include "test_api_v1_layout.h"
#include "test_gfx_record.h"
#include "api/cmm_draw_scope.h"
#include "mod_discovery/cmm_registry.h"
#include <array>
#include <atomic>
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
        // 对照：同一图层不声明游戏画面时整批通过，证明拒绝只来自声明本身。
        // Control: the same layer without the declaration passes, proving the refusal comes from the
        // declaration alone.
        effect.include_game_frame = 0;
        API_EXPECT(api.submit_draw_commands(commands, 2) != 0);
        API_EXPECT(appended == 2);
        effect.include_game_frame = 1;
        appended = 0;
        API_EXPECT(api.submit_draw_commands(commands, 2) == 0 && appended == 0);
    }
    // 批量路线属于分辨率层校验，不经过拒绝计数，因此计数保持注册路线的两次。
    // The batch route rejects in the layer resolver rather than through the refusal counters, so the count
    // stays where the registration route left it.
    counters = ReadGameFrameCounters();
    API_EXPECT(counters.refusals == 2 && counters.logEntries == 1);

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

int TestApiOperations() {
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
    API_EXPECT(draws == 2);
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
