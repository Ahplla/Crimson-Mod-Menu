// 验证模组生命周期契约：回调数据引用、注册归属、卸载重试、启动禁用状态与统一输入捕获查询。
// Verify the mod lifecycle contract: callback data references, registration ownership, unload retry,
// startup enable state and the unified input capture query.
#include "crimson_mod_menu.hpp"
#include "test_api_access.h"
#include "core/cmm_config.h"
#include "mod_discovery/cmm_registry.h"
#include "overlay/cmm_overlay.h"
#include "overlay/cmm_overlay_input.h"

#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <future>
#include <memory>
#include <thread>
#include <string>

#define LIFE_EXPECT(x) do { if (!(x)) { std::printf("[FAIL] test_mod_lifecycle:%d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {

// 回调数据引用计数：宿主每次取得或归还引用都会记录一次。
// Callback data reference counter: the host records one entry per acquired or returned reference.
struct LifetimeCounter {
    int retained = 0;
    int released = 0;
};

void RetainData(void* user_data) { ++static_cast<LifetimeCounter*>(user_data)->retained; }
void ReleaseData(void* user_data) { ++static_cast<LifetimeCounter*>(user_data)->released; }
const CrimsonCallbackLifetime kLifetime{&RetainData, &ReleaseData};

int g_pageExits = 0;
int g_overlayDraws = 0;

void CountPageExit(const char*, void*) { ++g_pageExits; }
void CountPageRender(const char*, const CrimsonCustomRenderContext*, void*) {}
void CountOverlay(const char*, const CrimsonOverlayRenderContext*, void*) { ++g_overlayDraws; }

CrimsonModRegistration MakeRegistration(const char* mod_id) {
    CrimsonModRegistration reg{};
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = mod_id;
    reg.fallback_name = mod_id;
    reg.mod_version = "1.0.0";
    reg.mod_author = "Tester";
    return reg;
}

CrimsonCustomPageOptions MakePageOptions(void* user_data) {
    CrimsonCustomPageOptions options{};
    options.struct_size = sizeof(options);
    options.user_data = user_data;
    options.callbacks.on_render = &CountPageRender;
    options.callbacks.on_exit = &CountPageExit;
    return options;
}

// 按 ID 查找已注册模组，避免测试依赖模组列表下标。
// Look up a registered mod by ID so the test never depends on mod list indices.
bool HasRegisteredMod(const cmm::ModRegistry& registry, const char* mod_id) {
    cmm::RegisteredMod snapshot;
    std::size_t index = 0;
    return registry.GetModSnapshot(std::string(mod_id), index, snapshot);
}

// 注册归属、回调数据引用与卸载重试的组合验证。
// Combined verification of registration ownership, callback data references and unload retry.
int VerifyOwnershipAndLifetime() {
    using namespace cmm;
    auto& registry = ModRegistry::Instance();
    registry.Clear();
    const auto& api = TestApi();
    LIFE_EXPECT(CRIMSON_API_HAS(api, register_mod_owned));
    LIFE_EXPECT(CRIMSON_API_HAS(api, unregister_mod_owned));
    LIFE_EXPECT(CRIMSON_API_HAS(api, open_custom_page_owned));
    LIFE_EXPECT(CRIMSON_API_HAS(api, set_draw_layer));

    // 1. 无主路径：同一所有者可重复注册，仅大小写不同的 ID 视为同一文件而被拒绝。
    // 1. Ownerless path: the same owner may re-register, while IDs differing only in case are rejected as one file.
    auto plain = MakeRegistration("life_plain");
    LIFE_EXPECT(api.register_mod(&plain) == 1);
    LIFE_EXPECT(api.register_mod(&plain) == 1);
    auto clash = MakeRegistration("LIFE_PLAIN");
    LIFE_EXPECT(api.register_mod(&clash) == 0);
    LIFE_EXPECT(api.unregister_mod("life_plain") == 1);

    // 2. 归属句柄：创建返回非零句柄，更新必须带原句柄，错误句柄与无主接管都被拒绝。
    // 2. Ownership handle: creation returns a non-zero handle, updates must carry it, and wrong handles or ownerless takeover are refused.
    auto owned = MakeRegistration("life_owned");
    const std::uint64_t owner = api.register_mod_owned(&owned, 0);
    LIFE_EXPECT(owner != 0);
    auto update = MakeRegistration("life_owned");
    LIFE_EXPECT(api.register_mod_owned(&update, owner) == owner);
    LIFE_EXPECT(api.register_mod_owned(&update, owner + 1) == 0);
    LIFE_EXPECT(api.register_mod(&update) == 0);
    LIFE_EXPECT(HasRegisteredMod(registry, "life_owned"));
    LIFE_EXPECT(api.unregister_mod_owned("life_owned", owner + 1) == 0);
    LIFE_EXPECT(HasRegisteredMod(registry, "life_owned"));
    LIFE_EXPECT(api.unregister_mod_owned("life_owned", owner) == 1);
    LIFE_EXPECT(!HasRegisteredMod(registry, "life_owned"));

    // 3. 自定义页面：换页释放旧数据引用，已进入的页面退出回调只执行一次。
    // 3. Custom pages: a page switch releases the old data reference, and an entered page exits exactly once.
    auto pages = MakeRegistration("life_pages");
    LIFE_EXPECT(api.register_mod_owned(&pages, 0) != 0);
    LifetimeCounter first{}, second{}, entered{};
    auto options = MakePageOptions(&first);
    LIFE_EXPECT(api.open_custom_page_owned("life_pages", "page_a", &options, &kLifetime) == 1);
    LIFE_EXPECT(first.retained == 1 && first.released == 0);
    options = MakePageOptions(&second);
    LIFE_EXPECT(api.open_custom_page_owned("life_pages", "page_b", &options, &kLifetime) == 1);
    LIFE_EXPECT(first.released == 1);
    LIFE_EXPECT(second.retained == 1 && second.released == 0);
    options = MakePageOptions(&entered);
    LIFE_EXPECT(api.open_custom_page_owned("life_pages", "page_c", &options, &kLifetime) == 1);
    LIFE_EXPECT(second.released == 1);
    registry.EnsureCustomPageEntered();
    g_pageExits = 0;
    auto replacement = MakePageOptions(&entered);
    LIFE_EXPECT(api.open_custom_page_owned("life_pages", "page_d", &replacement, &kLifetime) == 1);
    LIFE_EXPECT(g_pageExits == 1);
    LIFE_EXPECT(entered.retained == 2 && entered.released == 1);
    LIFE_EXPECT(api.close_custom_page("life_pages") == 1);
    LIFE_EXPECT(entered.released == 2);
    LIFE_EXPECT(g_pageExits == 1);

    // 4. 叠加层：数据引用跟随图层存活，移除后不再绘制并归还引用。
    // 4. Overlay layers: the data reference follows the layer, and removal stops drawing and returns the reference.
    LifetimeCounter layer{};
    CrimsonOverlayLayer config{};
    config.fields = CRIMSON_OVERLAY_CONTENT | CRIMSON_OVERLAY_ORDER;
    config.display_name = "layer";
    config.on_render = &CountOverlay;
    config.user_data = &layer;
    config.z_order = 0;
    config.enabled = 1;
    const CrimsonDrawLayer draw{sizeof(CrimsonDrawLayer), config, nullptr, &kLifetime};
    LIFE_EXPECT(api.set_draw_layer("life_pages", "layer", &draw) == 1);
    LIFE_EXPECT(layer.retained == 1 && layer.released == 0);
    g_overlayDraws = 0;
    registry.RenderOverlayLayers({});
    LIFE_EXPECT(g_overlayDraws == 1);
    registry.RenderPresentLayers({sizeof(CrimsonPresentFrame), 0, nullptr, nullptr});
    LIFE_EXPECT(api.set_draw_layer("life_pages", "layer", nullptr) == 1);
    LIFE_EXPECT(layer.released == 1);
    // 缓存不能延迟旧内容的释放。回调内注销时，当前快照必须持有数据直到回调返回。
    // Cached entries must release replaced content. A self-removing callback keeps its data until the current dispatch returns.
    LifetimeCounter current{};
    auto selfRemoving = draw;
    selfRemoving.layer.user_data = &current;
    selfRemoving.layer.on_render = [](const char* id, const CrimsonOverlayRenderContext*, void* data) {
        auto& state = *static_cast<LifetimeCounter*>(data);
        if (!TestApi().set_draw_layer("life_pages", id, nullptr) || state.released) state.retained = -1;
    };
    LIFE_EXPECT(api.set_draw_layer("life_pages", "replace", &draw));
    registry.RenderPresentLayers({sizeof(CrimsonPresentFrame), 0, nullptr, nullptr});
    LIFE_EXPECT(api.set_draw_layer("life_pages", "replace", &selfRemoving));
    LIFE_EXPECT(layer.retained == 2 && layer.released == 2);
    registry.RenderOverlayLayers({});
    LIFE_EXPECT(current.retained == 1 && current.released == 1);
    int events = 0;
    CrimsonDrawLayer native{};
    native.struct_size = sizeof(native);
    native.layer.fields = CRIMSON_OVERLAY_CONTENT | CRIMSON_OVERLAY_ENABLED;
    native.layer.user_data = &events;
    native.layer.enabled = 1;
    native.layer.on_render = [](const char*, const CrimsonOverlayRenderContext*, void* data) {
        auto& value = *static_cast<int*>(data);
        value = value == 1 ? 3 : 5;
    };
    native.present = [](const char*, const CrimsonPresentFrame* f, void* data) {
        auto& value = *static_cast<int*>(data);
        value = f->before_resize ? (value | 2) : 1;
    };
    LIFE_EXPECT(api.set_draw_layer("life_pages", "native", &native));
    registry.RenderPresentLayers({sizeof(CrimsonPresentFrame), 0, nullptr, nullptr});
    LIFE_EXPECT(events == 1);
    // 一帧先更新 Present 内容，再调用同一图层的命令绘制回调。
    // One frame updates Present content first, then invokes the command draw callback on the same layer.
    registry.RenderOverlayLayers({});
    LIFE_EXPECT(events == 3);
    LIFE_EXPECT(registry.SetOverlayLayerEnabled("life_pages", "native", false));
    registry.RenderPresentLayers({sizeof(CrimsonPresentFrame), 1, nullptr, nullptr});
    LIFE_EXPECT(events == 3);
    LIFE_EXPECT(api.set_draw_layer("life_pages", "native", nullptr));
    LIFE_EXPECT(!registry.HasPresentLayers());
    registry.RenderOverlayLayers({});
    LIFE_EXPECT(g_overlayDraws == 1);

    // 4b. 任一启用图层可请求整帧前置，所有命令图层仍只绘制一次。
    // 4b. Any enabled layer may request pre-FG placement and all command layers draw once.
    int preFgCount = 0;
    int normalCount = 0;
    CrimsonDrawLayer preFg{};
    preFg.struct_size = sizeof(preFg);
    preFg.layer.fields = CRIMSON_OVERLAY_CONTENT | CRIMSON_OVERLAY_ENABLED | CRIMSON_OVERLAY_PRE_FG;
    preFg.layer.display_name = "Pre FG";
    preFg.layer.enabled = 1;
    preFg.layer.user_data = &preFgCount;
    preFg.layer.on_render = [](const char*, const CrimsonOverlayRenderContext*, void* data) {
        ++(*static_cast<int*>(data));
    };
    CrimsonDrawLayer normal{};
    normal.struct_size = sizeof(normal);
    normal.layer.fields = CRIMSON_OVERLAY_CONTENT | CRIMSON_OVERLAY_ENABLED;
    normal.layer.display_name = "Normal";
    normal.layer.enabled = 1;
    normal.layer.user_data = &normalCount;
    normal.layer.on_render = [](const char*, const CrimsonOverlayRenderContext*, void* data) {
        ++(*static_cast<int*>(data));
    };
    LIFE_EXPECT(api.set_draw_layer("life_pages", "pre_fg", &preFg) == 1);
    LIFE_EXPECT(api.set_draw_layer("life_pages", "normal", &normal) == 1);
    LIFE_EXPECT(registry.HasEnabledPreFgOverlayLayers());

    registry.RenderOverlayLayers({});
    LIFE_EXPECT(preFgCount == 1 && normalCount == 1);

    CrimsonDrawLayer presentOnly = preFg;
    presentOnly.layer.on_render = nullptr;
    presentOnly.present = [](const char*, const CrimsonPresentFrame*, void*) {};
    LIFE_EXPECT(api.set_draw_layer("life_pages", "present_only", &presentOnly) == 1);
    CrimsonDrawLayer toggleOnly{};
    toggleOnly.struct_size = sizeof(toggleOnly);
    toggleOnly.layer.fields = CRIMSON_OVERLAY_ENABLED;
    toggleOnly.layer.enabled = 0;
    LIFE_EXPECT(api.set_draw_layer("life_pages", "pre_fg", &toggleOnly) == 1);
    LIFE_EXPECT(registry.HasEnabledPreFgOverlayLayers());
    registry.RenderOverlayLayers({});
    LIFE_EXPECT(preFgCount == 1 && normalCount == 2);
    LIFE_EXPECT(api.set_draw_layer("life_pages", "present_only", nullptr) == 1);
    LIFE_EXPECT(!registry.HasEnabledPreFgOverlayLayers());
    toggleOnly.layer.enabled = 1;
    LIFE_EXPECT(api.set_draw_layer("life_pages", "pre_fg", &toggleOnly) == 1);
    LIFE_EXPECT(registry.HasEnabledPreFgOverlayLayers());

    // 仅传 PRE_FG 而不传 CONTENT 会被拒绝，防止无内容更新。
    // Passing PRE_FG alone without CONTENT is rejected.
    CrimsonDrawLayer flagOnly{};
    flagOnly.struct_size = sizeof(flagOnly);
    flagOnly.layer.fields = CRIMSON_OVERLAY_PRE_FG;
    LIFE_EXPECT(api.set_draw_layer("life_pages", "pre_fg", &flagOnly) == 0);

    // 替换内容但不再声明 PRE_FG 时应自动恢复为常规阶段。
    // Replacing content without PRE_FG resets the layer back to the normal pass.
    preFg.layer.fields = CRIMSON_OVERLAY_CONTENT | CRIMSON_OVERLAY_ENABLED;
    LIFE_EXPECT(api.set_draw_layer("life_pages", "pre_fg", &preFg) == 1);
    LIFE_EXPECT(!registry.HasEnabledPreFgOverlayLayers());
    LIFE_EXPECT(api.set_draw_layer("life_pages", "pre_fg", nullptr) == 1);
    LIFE_EXPECT(api.set_draw_layer("life_pages", "normal", nullptr) == 1);

    registry.Clear();

    // 5. 卸载重试：回调内停止被拒绝且保留状态，回调结束后停止成功，重复停止不再清理。
    // 5. Unload retry: stopping inside a callback is refused with state retained, stopping afterwards succeeds, and a repeat performs no cleanup.
    crimson::App app("life_stop", "Life Stop");
    app.Tab("General", "General").Section("Main", "Main").Toggle("flag", "Flag", false);
    LIFE_EXPECT(app.Start(GetModuleHandleW(nullptr)));
    bool inner = true;
    LIFE_EXPECT(app.SetOverlay("stop_layer", "Stop Layer", [&app, &inner](const CrimsonOverlayRenderContext&) {
        inner = app.TryStop();
    }));
    registry.RenderOverlayLayers({});
    LIFE_EXPECT(!inner);
    LIFE_EXPECT(app.IsStarted());
    LIFE_EXPECT(app.TryStop());
    LIFE_EXPECT(!app.IsStarted());
    LIFE_EXPECT(app.TryStop());
    registry.Clear();

    // 回调请求停止后，外部停止线程必须等到该回调返回才能销毁对象。
    // After a callback requests stop, the external stopper must wait for its return before destruction.
    auto deferred = std::make_unique<crimson::App>("life_deferred", "Deferred Stop");
    deferred->Tab("General", "General").Section("Main", "Main").Toggle("test", "Test", false);
    LIFE_EXPECT(deferred->Start(GetModuleHandleW(nullptr)));
    std::promise<void> stopped, resume, waiting;
    auto completion = stopped.get_future();
    auto release = resume.get_future();
    LIFE_EXPECT(deferred->SetOverlay("stop", "Stop", [&](const CrimsonOverlayRenderContext&) {
        deferred->Stop();
        stopped.set_value();
        release.wait();
    }));
    std::thread render([&] { registry.RenderOverlayLayers({}); });
    const bool callbackStopped = completion.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
    auto drain = std::async(std::launch::async, [&] {
        waiting.set_value();
        return deferred->TryStop();
    });
    waiting.get_future().wait();
    const bool blocked = drain.wait_for(std::chrono::milliseconds(50)) == std::future_status::timeout;
    resume.set_value();
    const bool finished = drain.get();
    if (finished && blocked) deferred.reset();
    render.join();
    LIFE_EXPECT(callbackStopped && blocked && finished);
    registry.Clear();
    return 0;
}

// 启动禁用状态与统一输入捕获查询。
// Startup enable state and the unified input capture query.
int VerifyEnableAndCapture() {
    using namespace cmm;
    auto& registry = ModRegistry::Instance();
    auto& config = HostConfigStore::Instance();
    auto& input = OverlayInput::Instance();
    auto& overlay = Overlay::Instance();
    const auto& api = TestApi();
    LIFE_EXPECT(CRIMSON_API_HAS(api, is_input_captured));

    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const auto directory = std::filesystem::path(exe).parent_path();
    const auto iniPath = directory / L"cmm_test_mod_lifecycle.ini";
    const auto placeholder = directory / L"cmm_test_mod_lifecycle_absent.ini";
    std::error_code ec;
    std::filesystem::remove(placeholder, ec);
    struct Cleanup {
        std::wstring path;
        ~Cleanup() {
            ModRegistry::Instance().Clear();
            auto& input = OverlayInput::Instance();
            input.SetTextEditing(false, false);
            input.SetMenuOpen(false);
            input.Reset();
            HostConfigStore::Instance().SetPath(path);
            HostConfigStore::Instance().ResetDefaults();
        }
    } cleanup{config.GetPath()};

    // 1. 启动查询：只写入 [Mods] 并设置路径，不载入完整配置也不再等待渲染线程派发。
    // 1. Startup query: write only the [Mods] section and set the path, without a full load or a render-thread dispatch.
    {
        std::ofstream file(iniPath, std::ios::binary);
        file << "[Mods]\r\nlife_disabled=0\r\nlife_enabled=1\r\n";
    }
    config.SetPath(iniPath.wstring());
    registry.Clear();
    LIFE_EXPECT(!registry.IsModEnabled("life_disabled"));
    LIFE_EXPECT(registry.IsModEnabled("life_enabled"));
    LIFE_EXPECT(registry.IsModEnabled("life_unknown"));
    auto disabled = MakeRegistration("life_disabled");
    LIFE_EXPECT(api.register_mod(&disabled) == 1);
    LIFE_EXPECT(api.is_mod_enabled("life_disabled") == 0);
    LIFE_EXPECT(api.unregister_mod("life_disabled") == 1);
    std::filesystem::remove(iniPath, ec);
    config.SetPath(placeholder.wstring());

    // 2. 输入捕获：待打开请求、已打开菜单与关闭过渡都算占用，完全关闭后释放。
    // 2. Input capture: a pending open request, an open menu and the close transition all count as captured; a finished close releases it.
    overlay.Open();
    overlay.Close();
    overlay.FinishClose();
    input.Reset();
    input.SetTextEditing(false, false);
    input.SetMenuOpen(false);
    registry.ClearDialogs();
    LIFE_EXPECT(api.is_input_captured() == 0);
    overlay.RequestOpen();
    LIFE_EXPECT(api.is_input_captured() == 1);
    overlay.Open();
    LIFE_EXPECT(api.is_input_captured() == 1);
    overlay.Close();
    LIFE_EXPECT(api.is_input_captured() == 1);
    overlay.FinishClose();
    LIFE_EXPECT(api.is_input_captured() == 0);

    // 3. 独立弹窗在菜单关闭时同样占用输入，取消后立即释放。
    // 3. A standalone dialog captures input while the menu is closed and releases it once cancelled.
    auto dialogMod = MakeRegistration("life_dialog");
    LIFE_EXPECT(api.register_mod(&dialogMod) == 1);
    CrimsonDialogOptions dialog{};
    dialog.message = "Question";
    LIFE_EXPECT(registry.ShowDialog("life_dialog", dialog) != 0);
    LIFE_EXPECT(api.is_input_captured() == 1);
    registry.ClearDialogs();
    registry.DispatchDialogResults();
    LIFE_EXPECT(api.is_input_captured() == 0);
    LIFE_EXPECT(api.unregister_mod("life_dialog") == 1);
    return 0;
}

} // namespace

// 依次验证注册归属与回调数据引用。
// Verify registration ownership and callback data references in order.
int TestModRegistrationOwnership() {
    const int result = VerifyOwnershipAndLifetime();
    if (result == 0) std::printf("[PASS] TestModRegistrationOwnership\n");
    return result;
}

// 依次验证启动禁用状态与统一输入捕获查询。
// Verify the startup enable state and the unified input capture query in order.
int TestModStartupStateAndInputCapture() {
    const int result = VerifyEnableAndCapture();
    if (result == 0) std::printf("[PASS] TestModStartupStateAndInputCapture\n");
    return result;
}
