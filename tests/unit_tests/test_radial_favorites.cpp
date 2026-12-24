// 验证作者显示标志、真实菜单添加导航、收藏持久化及输入隔离。
// Verify author placement flags, real-menu add navigation, favorite persistence and input isolation.
#include "crimson_mod_menu.hpp"
#include "test_api_access.h"
#include "core/cmm_config.h"
#include "overlay/ui/cmm_ui_controller.h"
#include "bridge/cmm_i18n.h"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace cmm::ui {
struct RadialFavoritesTestAccess {
    static bool Input(UiController& controller, OverlayAction action) {
        return controller.ProcessInputs(ComputeViewportMetrics(1920, 1080), {action}, {}, "eng");
    }
    static void AllowToggle(UiController& controller) { controller.m_lastOpen = MenuToggleClock::time_point::min(); }
    static bool Add(UiController& controller) { return controller.AddFocusedToRadial(); }
};
}

int TestRadialFavorites() {
    using namespace cmm;
    using namespace cmm::ui;
#define FAVORITE_CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Radial favorites:%d: %s\n", __LINE__, #x); return 1; } } while (false)
    auto& config = HostConfigStore::Instance();
    auto& registry = ModRegistry::Instance();
    const auto previousPath = config.GetPath();
    const auto previousEntries = config.GetSnapshot().radial_entries;
    const bool previousAutoSave = config.GetSnapshot().auto_save;
    const auto testPath = std::filesystem::temp_directory_path() / "cmm_radial_favorites_test.ini";
    struct Cleanup {
        std::wstring path;
        std::vector<RadialEntry> entries;
        std::filesystem::path test;
        bool autoSave;
        ~Cleanup() {
            auto& cfg = HostConfigStore::Instance();
            for (const auto& entry : cfg.GetSnapshot().radial_entries) cfg.RemoveRadialEntry(entry);
            for (const auto& entry : entries) cfg.AddRadialEntry(entry);
            cfg.SetPath(path);
            cfg.UpdateAutoSave(autoSave);
            ModRegistry::Instance().Clear();
            std::error_code ec;
            std::filesystem::remove(test, ec);
        }
    } cleanup{previousPath, previousEntries, testPath, previousAutoSave};
    registry.Clear();
    for (const auto& entry : previousEntries) config.RemoveRadialEntry(entry);
    config.SetPath(testPath.wstring());
    std::error_code ec;
    std::filesystem::remove(testPath, ec);
    const RadialEntry whole{"Favorite.Mod", {}, {}}, individual{"Favorite.Mod", "Tab:=[]", "选项 . One"};
    const auto revision = config.RadialEntriesRevision();
    FAVORITE_CHECK(config.AddRadialEntry(whole));
    FAVORITE_CHECK(config.AddRadialEntry(individual));
    FAVORITE_CHECK(config.AddRadialEntry(whole));
    FAVORITE_CHECK(!config.AddRadialEntry({"", {}, {}}));
    FAVORITE_CHECK(!config.AddRadialEntry({"mod", "tab", ""}));
    FAVORITE_CHECK(!config.AddRadialEntry({"mod\nother", {}, {}}));
    FAVORITE_CHECK(config.RadialEntriesRevision() == revision + 2);
    FAVORITE_CHECK(config.SaveNow());
    config.RemoveRadialEntry(whole);
    config.RemoveRadialEntry(individual);
    auto loaded = config.Load();
    FAVORITE_CHECK(loaded.radial_entries == std::vector<RadialEntry>({whole, individual}));
    config.ResetDefaults();
    FAVORITE_CHECK(config.GetSnapshot().radial_entries == loaded.radial_entries);
    FAVORITE_CHECK(config.RemoveRadialEntry(whole) && config.SaveNow());
    FAVORITE_CHECK(config.Load().radial_entries == std::vector<RadialEntry>({individual}));
    config.RemoveRadialEntry(individual);
    FAVORITE_CHECK(config.SaveNow() && config.Load().radial_entries.empty());

    struct State { int changes = 0, saves = 0; } state;
    auto& changes = state.changes;
    CrimsonModRegistration registration{};
    registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    registration.struct_size = sizeof(registration);
    registration.mod_id = "favorite_test";
    registration.fallback_name = "Favorite test";
    registration.user_data = &state;
    registration.get_tabs = [](const char*, CrimsonModTabList* out, void*) -> int {
        static CrimsonModTabDescriptor tabs[]{{"main", "Main"}, {"extra", "Extra"}};
        out->tabs = tabs; out->tab_count = 2; return 1;
    };
    registration.get_tab_content = [](const char*, const char*, CrimsonModTabContent* out, void*) -> int {
        static CrimsonModSettingItem items[]{crimson::Toggle("both", "Both", false),
            crimson::Toggle("only", "Only", false), crimson::Toggle("hide", "Hide", false),
            crimson::Text("text", "Text fallback", "value"), crimson::Toggle("readonly", "Read only fallback", false),
            crimson::Button("confirm", "Confirmation fallback")};
        items[4].read_only = 1;
        items[5].constraints.confirm_message = "Confirm action";
        static CrimsonModSection section{"items", "Items", items, 6};
        out->sections = &section; out->section_count = 1; return 1;
    };
    registration.on_setting_changed = [](const char*, const char*, const CrimsonSettingValue*, void* user) { ++static_cast<State*>(user)->changes; };
    registration.on_save_config = [](const CrimsonModConfigEntry*, uint32_t, void* user) { ++static_cast<State*>(user)->saves; };
    FAVORITE_CHECK(TestApi().register_mod(&registration));
    FAVORITE_CHECK(TestApi().set_item_radial("favorite_test", "main", "only", CRIMSON_RADIAL_ONLY | CRIMSON_RADIAL_PIN));
    FAVORITE_CHECK(TestApi().set_item_radial("favorite_test", "main", "hide", CRIMSON_RADIAL_HIDE));
    FAVORITE_CHECK(TestApi().set_item_radial("favorite_test", "main", "text", CRIMSON_RADIAL_ONLY));
    FAVORITE_CHECK(TestApi().set_item_radial("favorite_test", "main", "readonly", CRIMSON_RADIAL_ONLY));
    FAVORITE_CHECK(TestApi().set_item_radial("favorite_test", "main", "confirm", CRIMSON_RADIAL_ONLY));
    FAVORITE_CHECK(!TestApi().set_item_radial("favorite_test", "main", "both", CRIMSON_RADIAL_ONLY | CRIMSON_RADIAL_HIDE));
    FAVORITE_CHECK(!TestApi().set_item_radial("favorite_test", "main", "both", 8u));
    UiController controller;
    auto& model = controller.TestModel();
    model.inDetail = true; model.activeModId = "favorite_test";
    const auto rowOf = [&](const char* key) {
        for (std::size_t i = 0; i < model.rows.size(); ++i) if (model.rows[i].item.key == key) return i;
        return SIZE_MAX;
    };
    model.Rebuild("eng");
    FAVORITE_CHECK(rowOf("both") != SIZE_MAX && rowOf("hide") != SIZE_MAX && rowOf("only") == SIZE_MAX && rowOf("text") != SIZE_MAX);
    FAVORITE_CHECK(rowOf("readonly") != SIZE_MAX && rowOf("confirm") != SIZE_MAX);
    model.selectedRowIndex = 0;
    FAVORITE_CHECK(model.rows[0].kind == RowKind::Section && !RadialFavoritesTestAccess::Add(controller));
    model.search.active = true; model.search.query = "Only";
    model.Rebuild("eng");
    FAVORITE_CHECK(std::none_of(model.search.results.begin(), model.search.results.end(), [](const auto& result) {
        return result.tab_index == 0 && result.item_key == "only";
    }));
    controller.BeginRadialSelection();
    model.Rebuild("eng");
    FAVORITE_CHECK(!model.inDetail && model.radialSelection && !model.search.active);
    FAVORITE_CHECK(RadialFavoritesTestAccess::Input(controller, OverlayAction::Activate));
    model.Rebuild("eng");
    FAVORITE_CHECK(model.inDetail && rowOf("only") != SIZE_MAX && rowOf("hide") == SIZE_MAX && rowOf("text") == SIZE_MAX);
    FAVORITE_CHECK(rowOf("readonly") == SIZE_MAX && rowOf("confirm") == SIZE_MAX);
    model.selectedRowIndex = rowOf("only");
    RadialFavoritesTestAccess::Input(controller, OverlayAction::NavRight);
    RadialFavoritesTestAccess::Input(controller, OverlayAction::ResetDefault);
    FAVORITE_CHECK(changes == 0);
    RadialFavoritesTestAccess::Input(controller, OverlayAction::Activate);
    FAVORITE_CHECK(changes == 0 && controller.ConsumeRadialReturnRequest() && !controller.ConsumeRadialReturnRequest());
    FAVORITE_CHECK(config.GetSnapshot().radial_entries == std::vector<RadialEntry>({{"favorite_test", "main", "only"}}));
    FAVORITE_CHECK(TestApi().set_item_radial("favorite_test", "main", "only", CRIMSON_RADIAL_HIDE));
    FAVORITE_CHECK(!RadialFavoritesTestAccess::Add(controller));

    // 普通菜单的添加只改变收藏，不改变控件值，不启动选择模式或搜索弹窗。
    // Adding from the ordinary menu changes only favorites, without changing values or opening selection mode or search.
    controller.NotifyOpened();
    model.Rebuild("eng");
    model.selectedRowIndex = rowOf("both");
    RadialFavoritesTestAccess::Input(controller, OverlayAction::EditPath);
    FAVORITE_CHECK(changes == 0 && !controller.ConsumeRadialReturnRequest() && !model.radialSelection && !model.search.active);
    FAVORITE_CHECK(config.GetSnapshot().radial_entries.size() == 2);
    controller.BeginRadialSelection();
    model.Rebuild("eng");
    RadialFavoritesTestAccess::Input(controller, OverlayAction::RadialAdd);
    FAVORITE_CHECK(controller.ConsumeRadialReturnRequest());
    FAVORITE_CHECK(config.GetSnapshot().radial_entries.back() == RadialEntry({"favorite_test", {}, {}}));
    controller.BeginRadialSelection();
    model.Rebuild("eng");
    RadialFavoritesTestAccess::Input(controller, OverlayAction::BackOrClose);
    FAVORITE_CHECK(controller.ConsumeRadialReturnRequest());

    // 选择前已有未保存值时，返回列表和关闭选择模式都不调用保存或丢弃。
    // With existing unsaved values, returning to the list and closing selection mode neither saves nor discards them.
    config.UpdateAutoSave(false);
    controller.BeginRadialSelection();
    model.Rebuild("eng");
    RadialFavoritesTestAccess::Input(controller, OverlayAction::Activate);
    model.Rebuild("eng");
    FAVORITE_CHECK(registry.InteractWithItem(0, 0, 0, 0, 0, nullptr, "favorite_test", "main", "both"));
    FAVORITE_CHECK(registry.HasUnsavedChanges(0) && changes == 1 && state.saves == 0);
    RadialFavoritesTestAccess::Input(controller, OverlayAction::BackOrClose);
    FAVORITE_CHECK(!model.inDetail && !model.savePrompt.active && registry.HasUnsavedChanges(0));
    model.Rebuild("eng");
    RadialFavoritesTestAccess::Input(controller, OverlayAction::Activate);
    model.Rebuild("eng");
    // 跳过打开防抖窗口，以验证选择模式下开关热键直接退回轮盘且不弹窗。
    // Bypass the open debounce window to verify ToggleOpen returns to the wheel without prompting.
    RadialFavoritesTestAccess::AllowToggle(controller);
    FAVORITE_CHECK(RadialFavoritesTestAccess::Input(controller, OverlayAction::ToggleOpen));
    FAVORITE_CHECK(controller.ConsumeRadialReturnRequest() && !model.savePrompt.active && changes == 1 && state.saves == 0);
    RegisteredMod current;
    FAVORITE_CHECK(registry.GetModSnapshot(0, current) && current.tabs[0].sections[0].items[0].current_value.bool_val);
    std::puts("[PASS] TestRadialFavorites");
    return 0;
#undef FAVORITE_CHECK
}
