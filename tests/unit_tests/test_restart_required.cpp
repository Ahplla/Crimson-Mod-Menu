// 验证真实控件编辑、保存入口、刷新、失败与重入情况下的重启通知。
// Verify restart notices through real control edits, save entry points, refreshes, failures and reentrancy.
#include "crimson_mod_menu.hpp"
#include "test_api_access.h"
#include "mod_discovery/cmm_registry.h"
#include "overlay/ui/cmm_ui_controller.h"
#include "core/cmm_config.h"
#include "bridge/cmm_i18n.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace cmm::ui {
struct RestartRequiredTestAccess {
    static void Save(UiController& c) { c.SaveCurrentMod("eng"); }
    static void AutoSave(UiController& c) { c.AutoSaveActiveMod(); }
    static void SaveAll(UiController& c) { c.SaveAllModsSilent(); }
    static bool Close(UiController& c) { return c.RequestCloseMenu(); }
    static bool Leave(UiController& c, int choice) { return c.ExecuteSavePromptChoice(choice); }
    static bool Poll(UiController& c) { return c.ProcessInputsCore({}, {}, {}, "eng"); }
};
}

namespace {
struct RestartState {
    std::array<CrimsonModSettingItem, 7> items{
        crimson::RequiresRestart(crimson::Toggle("startup", "Startup", false)),
        crimson::Toggle("ordinary", "Ordinary", false),
        crimson::RequiresRestart(crimson::Text("path", "Path", "initial", 64)),
        crimson::RequiresRestart(crimson::IntSlider("count", "Count", 1, 1, 5)),
        crimson::RequiresRestart(crimson::Toggle("readonly", "Read only", false)),
        crimson::RequiresRestart(crimson::Toggle("hidden", "Hidden", false)),
        crimson::RequiresRestart(crimson::Button("action", "Action"))
    };
    std::array<cmm::OwnedSettingValue, 7> values;
    CrimsonModSection section{};
    int saves = 0;
    bool fail = false, reenter = false;
    RestartState() {
        items[4].read_only = 1;
        items[5].hidden = 1;
        for (std::size_t i = 0; i < items.size(); ++i) values[i] = cmm::OwnedSettingValue::FromC(items[i].current_value);
    }
};
}

int TestRestartRequired() {
    using namespace cmm;
    using namespace cmm::ui;
#define RESTART_CHECK(x) do { if (!(x)) { std::printf("[FAIL] Restart:%d: %s\n", __LINE__, #x); return 1; } } while (false)
    auto& registry = ModRegistry::Instance();
    registry.Clear();
    RestartState state;
    CrimsonModRegistration reg{};
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "restart_test";
    reg.fallback_name = "Restart Test";
    reg.user_data = &state;
    reg.get_tabs = [](const char*, CrimsonModTabList* out, void*) -> int {
        static CrimsonModTabDescriptor tabs[]{{"settings", "Settings"}, {"other", "Other"}};
        out->tabs = tabs; out->tab_count = 2; return 1;
    };
    reg.get_tab_content = [](const char*, const char*, CrimsonModTabContent* out, void* user) -> int {
        auto& s = *static_cast<RestartState*>(user);
        for (std::size_t i = 0; i < s.items.size(); ++i) s.items[i].current_value = s.values[i].ToC();
        s.section = {"settings", "Settings", s.items.data(), static_cast<uint32_t>(s.items.size())};
        out->sections = &s.section; out->section_count = 1; return 1;
    };
    reg.on_setting_changed = [](const char*, const char* key, const CrimsonSettingValue* value, void* user) {
        auto& s = *static_cast<RestartState*>(user);
        for (std::size_t i = 0; i < s.items.size(); ++i)
            if (std::strcmp(s.items[i].key, key) == 0) s.values[i] = OwnedSettingValue::FromC(*value);
    };
    reg.on_save_config = [](const CrimsonModConfigEntry*, uint32_t, void* user) {
        auto& s = *static_cast<RestartState*>(user);
        ++s.saves;
        if (s.fail) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        if (s.reenter) {
            s.reenter = false;
            ModRegistry::Instance().SetItemTextValue(0, 0, 0, 2, "changed during save");
        }
    };
    RESTART_CHECK(TestApi().register_mod(&reg));
    registry.EnsureModTabsLoaded(0, "eng");
    registry.EnsureTabContentLoaded(0, 0, "eng");
    auto change = [&](const char* key, CrimsonSettingValue value, const char* tab = "settings") {
        return registry.ApplySettingChange(reg.mod_id, tab, key, OwnedSettingValue::FromC(value));
    };
    auto dismiss = [&] {
        const auto dialog = registry.GetActiveDialog();
        const bool ok = dialog && dialog->restart_notice && !dialog->on_result &&
            dialog->message.starts_with("Restart Test ") && dialog->message.find('\n') == std::string::npos &&
            registry.CompleteDialog(dialog->handle, CRIMSON_DIALOG_YES);
        registry.DispatchDialogResults();
        return ok && !registry.GetActiveDialog();
    };
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());
    RESTART_CHECK(change("ordinary", crimson::Value(true)));
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());
    RESTART_CHECK(change("startup", crimson::Value(false)));
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());
    RESTART_CHECK(registry.InteractWithItem(0, 0, 0, 0, 0));
    RESTART_CHECK(registry.InteractWithItem(0, 0, 0, 0, 0));
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());
    RESTART_CHECK(!change("readonly", crimson::Value(true)));
    RESTART_CHECK(registry.InteractWithItem(0, 0, 0, 6, 0));
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());

    // 不同输入类型共用通知，重复保存不会产生重复弹窗。
    // Different input types share the notice and repeated saves do not duplicate it.
    RESTART_CHECK(registry.InteractWithItem(0, 0, 0, 3, 1));
    RESTART_CHECK(registry.SetItemTextValue(0, 0, 0, 2, "edited"));
    RESTART_CHECK(change("hidden", crimson::Value(true)));
    RESTART_CHECK(registry.SaveMod(0));
    const auto notice = registry.GetActiveDialog();
    RESTART_CHECK(notice);
    RESTART_CHECK(change("startup", crimson::Value(true)) && registry.SaveMod(0));
    RESTART_CHECK(registry.GetActiveDialog()->handle == notice->handle && dismiss());
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());
    RESTART_CHECK(registry.ResetToDefaults(0, 0) && registry.SaveMod(0) && dismiss());
    RESTART_CHECK(registry.ResetToDefaults(0, 0) && registry.SaveMod(0) && !registry.GetActiveDialog());

    // 页签刷新、重新传入内容和同键的其他页签不能丢失或串用修改基线。
    // Refreshes, replacement content and matching keys on other tabs must not lose or mix edit baselines.
    RESTART_CHECK(change("startup", crimson::Value(true)));
    RESTART_CHECK(registry.RefreshTab(reg.mod_id, "settings"));
    registry.EnsureTabContentLoaded(0, 0, "zho-cn");
    CrimsonModTabContent replacement{};
    reg.get_tab_content("settings", "eng", &replacement, &state);
    RESTART_CHECK(registry.UpdateTabContent(reg.mod_id, "settings", &replacement));
    RESTART_CHECK(registry.UpdateItem(reg.mod_id, "settings", "startup", state.items[0]));
    RESTART_CHECK(registry.SaveMod(0) && dismiss());
    registry.EnsureTabContentLoaded(0, 1, "eng");
    RESTART_CHECK(change("startup", crimson::Value(false), "other"));
    RESTART_CHECK(registry.SaveMod(0) && dismiss());
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());
    RESTART_CHECK(change("startup", crimson::Value(false)));
    RESTART_CHECK(registry.DiscardModChanges(0));
    registry.EnsureTabContentLoaded(0, 0, "eng");
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());

    // 自主管理页签不参与宿主通知；缺少回调或回调异常时保留待保存状态。
    // Mod managed tabs do not trigger host notices; missing or failing callbacks preserve pending edits.
    RESTART_CHECK(registry.SetTabManaged(reg.mod_id, "settings", true));
    RESTART_CHECK(change("startup", crimson::Value(true)));
    RESTART_CHECK(registry.SaveMod(0) && !registry.GetActiveDialog());
    RESTART_CHECK(registry.SetTabManaged(reg.mod_id, "settings", false));
    RESTART_CHECK(change("startup", crimson::Value(false)));
    state.fail = true;
    RESTART_CHECK(!registry.SaveMod(0) && !registry.GetActiveDialog() && registry.HasUnsavedChanges(0));
    state.fail = false;
    RESTART_CHECK(registry.SaveMod(0) && dismiss());
    state.reenter = true;
    RESTART_CHECK(registry.SetItemTextValue(0, 0, 0, 2, "before save"));
    RESTART_CHECK(registry.SaveMod(0) && dismiss() && registry.HasUnsavedChanges(0));
    RESTART_CHECK(registry.SaveMod(0) && dismiss() && !registry.HasUnsavedChanges(0));

    // 实际控制器的手动保存、保存后关闭、自动保存及关闭时补保存都走同一通知路径。
    // Actual controller paths for manual save, save before close, auto save and final close save share the notice.
    UiController controller;
    auto& model = controller.TestModel();
    model.inDetail = true; model.activeModIndex = 0; model.activeModId = reg.mod_id;
    RESTART_CHECK(change("startup", crimson::Value(true)));
    state.fail = true;
    RestartRequiredTestAccess::Save(controller);
    const auto failure = I18nManager::Instance().GetText("cmm_status_save_failed", "Could not save settings. Please try again.");
    RESTART_CHECK(model.statusBanner == failure && !registry.GetActiveDialog());
    state.fail = false;
    RestartRequiredTestAccess::Save(controller);
    RESTART_CHECK(dismiss());
    RESTART_CHECK(change("startup", crimson::Value(false)));
    model.savePrompt.active = true; model.savePrompt.exitTarget = SavePromptExitTarget::CloseMenu;
    state.fail = true;
    RESTART_CHECK(RestartRequiredTestAccess::Leave(controller, 0));
    RESTART_CHECK(model.savePrompt.active && model.inDetail && registry.HasUnsavedChanges(0));
    RESTART_CHECK(!model.statusBanner.empty() && !registry.GetActiveDialog());
    state.fail = false;
    RESTART_CHECK(!RestartRequiredTestAccess::Leave(controller, 0) && dismiss());
    const bool oldAutoSave = HostConfigStore::Instance().GetSnapshot().auto_save;
    HostConfigStore::Instance().UpdateAutoSave(true);
    registry.ClearToasts();
    RESTART_CHECK(change("startup", crimson::Value(true)));
    RestartRequiredTestAccess::AutoSave(controller);
    RESTART_CHECK(!registry.GetActiveDialog() && registry.HasToastWork());
    const auto autoSaveToast = registry.GetToastFrame(100);
    RESTART_CHECK(autoSaveToast.request && autoSaveToast.request->title == "Restart Required" &&
                  autoSaveToast.request->message.starts_with("Restart Test "));
    registry.ClearToasts();
    RESTART_CHECK(change("startup", crimson::Value(false)));
    RestartRequiredTestAccess::SaveAll(controller);
    RESTART_CHECK(!registry.GetActiveDialog() && registry.HasToastWork());
    registry.ClearToasts();
    HostConfigStore::Instance().UpdateAutoSave(oldAutoSave);
    RESTART_CHECK(change("startup", crimson::Value(true)));
    model.savePrompt.active = true; model.savePrompt.exitTarget = SavePromptExitTarget::CloseMenu;
    RESTART_CHECK(TestApi().set_discard_callback(reg.mod_id, [](const char* const*, uint32_t, void*) -> int { return 0; }, nullptr));
    RESTART_CHECK(RestartRequiredTestAccess::Leave(controller, 1) && registry.HasUnsavedChanges(0) && model.inDetail);
    RESTART_CHECK(TestApi().set_discard_callback(reg.mod_id, nullptr, nullptr));
    model.savePrompt.active = true;
    RESTART_CHECK(!RestartRequiredTestAccess::Leave(controller, 1) && !registry.GetActiveDialog());

    RESTART_CHECK(TestApi().unregister_mod(reg.mod_id));
    reg.on_save_config = nullptr;
    RESTART_CHECK(TestApi().register_mod(&reg));
    registry.EnsureModTabsLoaded(0, "eng");
    registry.EnsureTabContentLoaded(0, 0, "eng");
    RESTART_CHECK(change("startup", crimson::Value(false)));
    RESTART_CHECK(!registry.SaveMod(0) && registry.HasUnsavedChanges(0) && !registry.GetActiveDialog());
    const auto& i18n = I18nManager::Instance();
    RESTART_CHECK(i18n.GetTextForLanguage("zho-cn", "cmm_restart_title") == "需要重启");
    RESTART_CHECK(i18n.GetTextForLanguage("eng", "cmm_restart_saved").find("restarting the game") != std::string::npos);
    registry.Clear();
    // 逐次触发实际的宿主配置写入，无需等待计时器。
    // Drive the real host store one worker attempt at a time, without sleeps.
    namespace fs = std::filesystem;
    auto& store = HostConfigStore::Instance();
    const auto dir = fs::temp_directory_path() / (L"cmm-menu-save-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    RESTART_CHECK(fs::create_directory(dir));
    struct Cleanup {
        HostConfigStore& store;
        fs::path dir;
        std::wstring oldPath;
        OverlayRendererMode oldRenderer;
        bool oldAutoSave;
        ~Cleanup() {
            ModRegistry::Instance().Clear();
            store.SetPath(oldPath);
            store.UpdateRenderer(oldRenderer);
            store.UpdateAutoSave(oldAutoSave);
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } cleanup{store, dir, store.GetPath(), store.GetSnapshot().renderer, oldAutoSave};
    const auto ini = dir / L"host.ini";
    const auto temporary = dir / L"host.ini.tmp";
    store.SetPath(ini.wstring());
    store.UpdateAutoSave(false);
    store.UpdateRenderer(OverlayRendererMode::Present);
    RESTART_CHECK(store.SaveNow());
    reg.mod_id = kHostModId;
    reg.get_tab_content = [](const char*, const char*, CrimsonModTabContent* out, void*) -> int {
        static const char* names[] = {"Present", "DirectComposition"};
        static auto item = crimson::RequiresRestart(crimson::Dropdown(kHostRendererKey, "Renderer", 0, names));
        item.current_value = crimson::Value(static_cast<int>(HostConfigStore::Instance().GetSnapshot().renderer));
        static CrimsonModSection section{"settings", "Settings", &item, 1};
        out->sections = &section;
        out->section_count = 1;
        return 1;
    };
    reg.on_setting_changed = [](const char*, const char*, const CrimsonSettingValue* value, void*) {
        auto& config = HostConfigStore::Instance();
        config.BeginMenuEdit();
        config.UpdateRenderer(static_cast<OverlayRendererMode>(value->int_val));
    };
    reg.on_save_config = [](const CrimsonModConfigEntry*, uint32_t, void*) {
        HostConfigStore::Instance().RequestMenuSave();
    };
    RESTART_CHECK(registry.RegisterMod(&reg));
    RESTART_CHECK(registry.SetDiscardCallback(kHostModId, [](const char* const*, uint32_t, void*) -> int {
        return HostConfigStore::Instance().DiscardMenuEdits() ? 1 : 0;
    }, nullptr));
    auto renderer = [&](OverlayRendererMode mode) {
        registry.EnsureModTabsLoaded(0, "eng");
        registry.EnsureTabContentLoaded(0, 0, "eng");
        return change(kHostRendererKey, crimson::Value(static_cast<int>(mode)));
    };
    auto prompt = [&](SavePromptExitTarget target) {
        model.inDetail = true;
        model.statusBanner.clear();
        if (target == SavePromptExitTarget::CloseMenu) RestartRequiredTestAccess::Close(controller);
        else controller.ReturnToModList();
        return model.savePrompt.active && model.savePrompt.exitTarget == target &&
            RestartRequiredTestAccess::Leave(controller, 0);
    };
    auto poll = [&] { return RestartRequiredTestAccess::Poll(controller); };
    const auto saved = i18n.GetText("cmm_status_saved", "Settings saved.");
    const auto present = OverlayRendererMode::Present;
    const auto composition = OverlayRendererMode::DirectComposition;

    model.activeModId = kHostModId;
    // 渲染器更改加入队列后，只有写入成功才提示重启。
    // A queued renderer change must not announce success until the write succeeds.
    RESTART_CHECK(renderer(composition) && prompt(SavePromptExitTarget::CloseMenu));
    RESTART_CHECK(poll() && model.savePrompt.active && model.statusBanner.empty() && !registry.GetActiveDialog());
    RESTART_CHECK(fs::create_directory(temporary));
    RESTART_CHECK(!store.FlushPendingSave() && poll() && !registry.GetActiveDialog());
    RESTART_CHECK(model.savePrompt.active && model.savePrompt.saveFailed && model.statusBanner == failure);
    RESTART_CHECK(registry.HasUnsavedChanges(0));
    RESTART_CHECK(!store.FlushPendingSave() && poll() && !registry.GetActiveDialog());
    RESTART_CHECK(fs::remove(temporary));
    // 自动重试，无需再次点击保存。
    // Automatic retry, without another Save click.
    RESTART_CHECK(store.FlushPendingSave() && dismiss());
    RESTART_CHECK(!poll() && !model.savePrompt.active && !model.savePrompt.saveFailed);
    RESTART_CHECK(!registry.HasUnsavedChanges(0) && model.statusBanner == saved);
    RESTART_CHECK(store.Load().renderer == composition && !registry.GetActiveDialog());

    // 写入失败后仍可放弃修改，同时取消重试和重启提示。
    // Discard remains interactive after a failure and cancels both the retry and the notice.
    RESTART_CHECK(renderer(present) && prompt(SavePromptExitTarget::ReturnToModList));
    RESTART_CHECK(fs::create_directory(temporary) && !store.FlushPendingSave() && poll());
    model.savePrompt.pendingChoice = 1;
    RESTART_CHECK(poll() && !model.inDetail && !model.savePrompt.active && !registry.HasUnsavedChanges(0));
    RESTART_CHECK(fs::remove(temporary) && store.FlushPendingSave() && !registry.GetActiveDialog());
    RESTART_CHECK(store.Load().renderer == composition);

    // 在写入前切回原渲染器，无需提示重启。
    // Replacing a queued save with the original renderer needs no restart.
    model.inDetail = true;
    RESTART_CHECK(renderer(present));
    RestartRequiredTestAccess::Save(controller);
    RESTART_CHECK(renderer(composition));
    RestartRequiredTestAccess::Save(controller);
    RESTART_CHECK(store.FlushPendingSave() && poll() && !registry.GetActiveDialog());
    RESTART_CHECK(model.statusBanner == saved && store.Load().renderer == composition);

    // 单独保存的状态提示也应在重试成功后更新。
    // The standalone Save banner must recover on a retry too.
    RESTART_CHECK(renderer(present));
    RestartRequiredTestAccess::Save(controller);
    RESTART_CHECK(fs::create_directory(temporary) && !store.FlushPendingSave() && poll());
    RESTART_CHECK(model.statusBanner == failure && !registry.GetActiveDialog());
    RESTART_CHECK(fs::remove(temporary) && store.FlushPendingSave() && poll() && dismiss());
    RESTART_CHECK(model.statusBanner == saved && store.Load().renderer == present);

    // 手动重试成功后仍应返回模组列表。
    // A manual retry still honors Return to list.
    RESTART_CHECK(renderer(composition) && prompt(SavePromptExitTarget::ReturnToModList));
    RESTART_CHECK(fs::create_directory(temporary) && !store.FlushPendingSave() && poll());
    RESTART_CHECK(fs::remove(temporary) && RestartRequiredTestAccess::Leave(controller, 0));
    RESTART_CHECK(poll() && model.savePrompt.active && !registry.GetActiveDialog());
    RESTART_CHECK(store.FlushPendingSave() && poll() && !model.inDetail && dismiss());

    // 取消后留在当前页面，后续重试成功时不能关闭新的编辑会话。
    // Cancel abandons the exit intent. A late retry must not close a new editing session.
    RESTART_CHECK(renderer(present) && prompt(SavePromptExitTarget::CloseMenu));
    RESTART_CHECK(fs::create_directory(temporary) && !store.FlushPendingSave() && poll());
    model.savePrompt.pendingChoice = 2;
    RESTART_CHECK(poll() && !model.savePrompt.active && model.inDetail);
    RESTART_CHECK(fs::remove(temporary) && store.FlushPendingSave() && poll() && dismiss());
    RESTART_CHECK(model.inDetail && model.statusBanner == saved);

    // 旧请求重试成功时，保留其后的未保存修改。
    // A newer edit remains pending when an older write succeeds on retry.
    RESTART_CHECK(renderer(composition) && prompt(SavePromptExitTarget::ReturnToModList));
    RESTART_CHECK(fs::create_directory(temporary) && !store.FlushPendingSave() && poll());
    RESTART_CHECK(renderer(present) && fs::remove(temporary) && store.FlushPendingSave() && poll() && dismiss());
    RESTART_CHECK(model.inDetail && model.savePrompt.active && !model.savePrompt.saveFailed);
    RESTART_CHECK(model.statusBanner.empty() && registry.HasUnsavedChanges(0) && store.GetSnapshot().renderer == present);
    model.savePrompt.pendingChoice = 1;
    RESTART_CHECK(poll() && !model.inDetail && store.GetSnapshot().renderer == composition);

    // 单独保存失败后请求关闭，重试成功时无需再次点击。
    // A close request made after a standalone failure needs no extra click on recovery.
    model.inDetail = true;
    RESTART_CHECK(renderer(present));
    RestartRequiredTestAccess::Save(controller);
    RESTART_CHECK(fs::create_directory(temporary) && !store.FlushPendingSave() && poll());
    RESTART_CHECK(RestartRequiredTestAccess::Close(controller) && model.savePrompt.active);
    RESTART_CHECK(fs::remove(temporary) && store.FlushPendingSave() && dismiss());
    RESTART_CHECK(!poll() && !model.savePrompt.active && model.statusBanner == saved);

    // 菜单关闭后仍可提示重启，但不能再次执行之前的退出请求。
    // A closed menu can still receive a restart notice, but cannot replay a stale exit.
    RESTART_CHECK(renderer(composition) && prompt(SavePromptExitTarget::CloseMenu));
    controller.NotifyClosing();
    RESTART_CHECK(!registry.GetActiveDialog() && store.FlushPendingSave() && dismiss());
    controller.NotifyOpened();
    RESTART_CHECK(poll() && !model.savePrompt.active && !registry.GetActiveDialog());
    RESTART_CHECK(store.Load().renderer == composition);
    std::printf("[PASS] TestRestartRequired\n");
    return 0;
}
