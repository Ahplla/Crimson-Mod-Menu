#include "crimson_mod_menu.hpp"
#include "test_api_access.h"
#include "bridge/cmm_i18n.h"
#include "core/cmm_file_browser.h"
#include "mod_discovery/cmm_registry.h"
#include "overlay/ui/cmm_ui_controller.h"
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace cmm::ui {
struct FileBrowserTestAccess {
    static void Queue(UiController& ui, FileBrowserRequest request) { ui.QueueFileBrowserIO(std::move(request)); }
    static void Poll(UiController& ui) { ui.PollFileBrowserIO(); }
    static void Close(UiController& ui) { ui.CloseFileBrowser(); }
};
}

#define AUDIT_CHECK(value) do { if (!(value)) { std::printf("[FAIL] AuditRegression:%d: %s\n", __LINE__, #value); return 1; } } while (false)

namespace {
struct QueryState {
    CrimsonModRegistration replacement{};
    bool replaceTabs = true, pushContent = false, refreshContent = false;
};
int NewTabs(const char*, CrimsonModTabList* out, void*) {
    static CrimsonModTabDescriptor tab{"settings", "New tabs"};
    *out = {&tab, 1};
    return 1;
}
int QueryTabs(const char*, CrimsonModTabList* out, void* user) {
    auto& state = *static_cast<QueryState*>(user);
    if (std::exchange(state.replaceTabs, false)) TestApi().register_mod(&state.replacement);
    static CrimsonModTabDescriptor tab{"settings", "Old tabs"};
    *out = {&tab, 1};
    return 1;
}
int QueryContent(const char*, const char*, CrimsonModTabContent* out, void* user) {
    auto& state = *static_cast<QueryState*>(user);
    static auto oldItem = crimson::Toggle("option", "Old content", false);
    static auto newItem = crimson::Toggle("option", "New content", true);
    static CrimsonModSection oldSection{"main", "Main", &oldItem, 1};
    static CrimsonModSection newSection{"main", "Main", &newItem, 1};
    if (std::exchange(state.pushContent, false)) {
        CrimsonModTabContent pushed{&newSection, 1};
        cmm::ModRegistry::Instance().UpdateTabContent("query_generation", "settings", &pushed);
    }
    if (std::exchange(state.refreshContent, false)) cmm::ModRegistry::Instance().RefreshTab("query_generation", "settings");
    *out = {&oldSection, 1};
    return 1;
}
}

int TestQueryGenerations() {
    auto& registry = cmm::ModRegistry::Instance();
    registry.Clear();
    QueryState state;
    auto& reg = state.replacement;
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "query_generation";
    reg.fallback_name = "Query generation";
    reg.mod_version = "7.3";
    reg.user_data = &state;
    reg.get_tabs = &NewTabs;
    reg.get_tab_content = &QueryContent;
    auto first = reg;
    first.get_tabs = &QueryTabs;
    AUDIT_CHECK(TestApi().register_mod(&first));
    const auto language = cmm::I18nManager::Instance().GetActiveLanguage();
    // 在查询中替换注册，旧结果不得覆盖新注册；再查询才能获得新页签。
    // Replace registration during a query; its old result must not overwrite the new registration, which is queried again.
    registry.EnsureModTabsLoaded(0, language);
    AUDIT_CHECK(!registry.GetModsSnapshot()[0].tabs_loaded);
    registry.EnsureModTabsLoaded(0, language);
    AUDIT_CHECK(registry.GetModsSnapshot()[0].tabs[0].title == "New tabs");
    state.pushContent = true;
    registry.EnsureTabContentLoaded(0, 0, language);
    AUDIT_CHECK(registry.GetModsSnapshot()[0].tabs[0].sections[0].items[0].title == "New content");
    AUDIT_CHECK(registry.RefreshTab(reg.mod_id, "settings"));
    state.refreshContent = true;
    registry.EnsureTabContentLoaded(0, 0, language);
    AUDIT_CHECK(!registry.GetModsSnapshot()[0].tabs[0].content_loaded);
    registry.EnsureTabContentLoaded(0, 0, language);
    AUDIT_CHECK(registry.GetModsSnapshot()[0].tabs[0].content_loaded);
    cmm::ui::UiModel model;
    model.inDetail = true;
    model.activeModId = reg.mod_id;
    model.Rebuild(language);
    AUDIT_CHECK(model.activeModVersion == "7.3");
    reg.mod_version = "";
    AUDIT_CHECK(TestApi().register_mod(&reg));
    model.Rebuild(language);
    AUDIT_CHECK(model.activeModVersion.empty());
    registry.Clear();
    std::printf("[PASS] TestQueryGenerations\n");
    return 0;
}

int TestFileBrowserBackgroundIo() {
    using namespace cmm;
    using namespace cmm::ui;
    wchar_t exe[32768]{};
    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    const auto directory = std::filesystem::path(exe).parent_path() / L"cmm_file_browser_test";
    std::filesystem::create_directories(directory / L"nested");
    struct Cleanup {
        std::filesystem::path directory;
        ~Cleanup() { std::error_code error; std::filesystem::remove_all(directory, error); }
    } cleanup{directory};
    { std::ofstream file(directory / L"allowed.txt"); file << "sample"; }
    { std::ofstream file(directory / L"filtered.bin"); file << "sample"; }
    const auto path = WideToUtf8(directory.c_str());
    FileBrowserRequest request;
    request.directory = path;
    request.filter = "*.TXT";
    const auto listing = ReadFileBrowser(request);
    AUDIT_CHECK(listing.error == FileBrowserError::None && listing.entries.size() == 2);
    AUDIT_CHECK(listing.entries[0].directory && listing.entries[1].name == "allowed.txt");
    request.operation = FileBrowserOperation::Select;
    request.path = WideToUtf8((directory / L"missing.txt").c_str());
    AUDIT_CHECK(ReadFileBrowser(request).error == FileBrowserError::Unavailable);
    request.mode = CRIMSON_FILE_SAVE;
    AUDIT_CHECK(ReadFileBrowser(request).error == FileBrowserError::None);
    request.path = WideToUtf8((directory / L"allowed.txt").c_str());
    AUDIT_CHECK(ReadFileBrowser(request).exists);

    // 人为占住后台通道，确认导航请求可合并且取消无需等待系统调用。
    // Occupy the background lane to verify navigation coalesces and cancellation never waits for system calls.
    const auto deadline = GetTickCount64() + 5000;
    while (IsBackgroundLaneBusy(BackgroundLane::FileBrowser) && GetTickCount64() < deadline) Sleep(1);
    auto gate = std::shared_ptr<void>(CreateEventW(nullptr, TRUE, FALSE, nullptr), [](void* h) { CloseHandle(h); });
    AUDIT_CHECK(gate);
    struct ReleaseGate { HANDLE gate; ~ReleaseGate() { SetEvent(gate); } } release{gate.get()};
    auto blocked = SubmitBackgroundTask<int>(BackgroundLane::FileBrowser, BackgroundApartment::Mta,
        [gate] { WaitForSingleObject(gate.get(), 5000); return 1; });
    AUDIT_CHECK(blocked);
    UiController ui;
    auto& browser = ui.TestModel().fileBrowser;
    browser.active = true;
    browser.currentDir = path;
    request = {FileBrowserOperation::Directory};
    request.path = "nested";
    FileBrowserTestAccess::Queue(ui, request);
    AUDIT_CHECK(browser.ioRequest && !browser.ioTask);
    request.path = ".";
    FileBrowserTestAccess::Queue(ui, request);
    AUDIT_CHECK(browser.ioRequest && browser.ioRequest->path == ".");
    FileBrowserTestAccess::Close(ui);
    AUDIT_CHECK(!browser.active && !browser.ioRequest && !browser.ioTask);
    browser.active = true;
    FileBrowserTestAccess::Queue(ui, request);
    SetEvent(gate.get());
    const auto readyBy = GetTickCount64() + 5000;
    while ((browser.ioRequest || browser.ioTask) && GetTickCount64() < readyBy) {
        FileBrowserTestAccess::Poll(ui);
        Sleep(1);
    }
    AUDIT_CHECK(!browser.ioRequest && !browser.ioTask && browser.error_utf8.empty());
    AUDIT_CHECK(browser.entries.size() == 3);
    FileBrowserTestAccess::Close(ui);
    std::printf("[PASS] TestFileBrowserBackgroundIo\n");
    return 0;
}
