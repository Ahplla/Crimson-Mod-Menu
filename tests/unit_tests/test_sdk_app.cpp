// 验证高层声明式 SDK（crimson::App）以及 Client / Mod 新增辅助接口的完整行为。
// Verify the declarative high-level SDK (crimson::App) and new Client / Mod helper methods end-to-end.
#include "crimson_mod_menu.hpp"
#include "bridge/cmm_i18n.h"
#include "mod_discovery/cmm_registry.h"
#include "mod_discovery/cmm_mod_persistence.h"

#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <stdexcept>
#include <string>

#define APP_EXPECT(x) do { if (!(x)) { std::printf("[FAIL] TestSdkApp:%d: %s\n", __LINE__, #x); return 1; } } while (false)

int TestSdkLocalization() {
    using namespace cmm;
    auto& registry = ModRegistry::Instance();
    registry.Clear();

    for (const auto& entry : crimson::language::Languages) {
        for (const char* alias : entry.aliases) {
            if (!alias) break;
            APP_EXPECT(I18nManager::CanonicalizeLanguageCode(alias) == entry.code);
        }
    }

    crimson::App app("sdk_locale", "Name");
    app.Description("Description").LocalizedInfo("PT_BR", "Nome", "Detalhes")
       .LocalizedInfo("por-br", "Nome oficial")
       .Homepage("https://example.com/", "Home", "Summary")
       .LocalizedHomepage("pt-br", "Início", "Resumo");
    auto tab = app.Tab("General", "General").Localized(" por_BR ", "Geral").Localized("pt-br", "Alias");
    auto section = tab.Section("Display", "Display").Localized("pt-BR", "Tela");
    auto color = section.Dropdown("Color", "Color", 1, {"Blue", "Green"});
    color.Localized("PT_br", "Cor", "Ajuda").Localized("unknown", "Other")
         .Localized("eng", "Colour").Localized("deu", "Farbe").Localized("fra", "Couleur")
         .Localized("zh-cn", "颜色").Localized("zh-tw", "顏色")
         .Localized("es-ES", "España").Localized("es-419", "México")
         .LocalizedTooltip("pt", "Dica")
         .LocalizedOptions("pt-br", {"Azul", "Verde"})
         .LocalizedOptions("de", {"Blau"}).LocalizedOptions("fr", {"Bleu", ""});
    section.EnumButton("Mode", "Mode", 0, {"A", "B"})
           .LocalizedOptions("por-br", {"Um", "Dois"}).LocalizedOptions("pt", {"X", "Y"});
    section.MultiSelect("Flags", "Flags", 2, {"A", "B"}).LocalizedOptions("pt", {"OK", "OK"});
    section.ProgressBar("Progress", "Progress", 1.0f, 0.0f, 100.0f).Localized("pt", "Progresso", "Barra");
    section.StatusBadge("State", "State", "OK").Localized("pt", "Estado", "Atual");
    APP_EXPECT(app.Start(GetModuleHandleW(nullptr)));

    struct Case { const char* alias; const char* code; const char* title; };
    for (const auto& test : {
        Case{"EN_us", "eng", "Colour"}, {"zh-Hans", "zho-cn", "颜色"}, {"zh-HK", "zho-tw", "顏色"},
        {"ko", "kor", "Color"}, {"ja", "jpn", "Color"}, {"de", "ger", "Farbe"}, {"fr", "fre", "Couleur"},
        {"es", "spa-es", "España"}, {"es_MX", "spa-mx", "México"}, {" PT_br ", "por-br", "Cor"},
        {"ru", "rus", "Color"}, {"it", "ita", "Color"}, {"pl", "pol", "Color"}, {"tr", "tur", "Color"},
        {"ar", "ara", "Color"}, {"brazilian", "por-br", "Cor"}}) {
        APP_EXPECT(I18nManager::CanonicalizeLanguageCode(test.alias) == test.code);
        APP_EXPECT(I18nManager::CanonicalizeLanguageCode(test.code) == test.code);
        registry.EnsureModListInfoLoaded(test.code);
        registry.EnsureModTabsLoaded(0, test.code);
        registry.EnsureTabContentLoaded(0, 1, test.code);
        const bool pt = std::string_view(test.code) == crimson::language::BrazilianPortuguese;
        if (pt) {
            APP_EXPECT(app.UpdateProgressBar("General", "Progress", 25.0f));
            APP_EXPECT(app.UpdateStatusBadge("General", "State", "OK"));
        }
        RegisteredMod mod;
        APP_EXPECT(registry.GetModSnapshot(0, mod) && mod.tabs.size() == 2);
        APP_EXPECT(mod.tabs[1].sections.size() == 1);
        const auto& display = mod.tabs[1].sections[0];
        const auto& items = display.items;
        APP_EXPECT(items.size() == 5 && items[0].key == "Color" && items[0].title == test.title);
        APP_EXPECT(items[0].default_value.int_val == 1 && items[0].current_value.int_val == 1);
        APP_EXPECT(items[0].options.size() == 2 && items[0].options[0] == (pt ? "Azul" : "Blue"));
        APP_EXPECT(items[0].options[1] == (pt ? "Verde" : "Green"));
        APP_EXPECT(items[0].tooltip == (pt ? "Dica" : ""));
        if (pt) {
            APP_EXPECT(mod.mod_name == "Nome oficial" && mod.mod_description == "Detalhes");
            APP_EXPECT(mod.tabs[0].title == "Início" && mod.tabs[1].title == "Geral");
            APP_EXPECT(display.title == "Tela" && items[0].description == "Ajuda");
            APP_EXPECT(items[1].options == std::vector<std::string>({"Um", "Dois"}));
            APP_EXPECT(items[2].options == std::vector<std::string>({"OK", "OK"}));
            APP_EXPECT(items[2].current_value.int_val == 2);
            APP_EXPECT(items[3].title == "Progresso" && items[3].description == "Barra");
            APP_EXPECT(items[4].title == "Estado" && items[4].description == "Atual");
        }
    }
    APP_EXPECT(I18nManager::CanonicalizeLanguageCode("unknown") == "Auto");
    APP_EXPECT(I18nManager::CanonicalizeLanguageCode("Deutsch") == "ger");
    APP_EXPECT(I18nManager::CanonicalizeLanguageCode("system") == "Auto");
    app.Stop();
    registry.Clear();
    std::printf("[PASS] TestSdkLocalization\n");
    return 0;
}

int TestSdkApp() {
    using namespace cmm;

    wchar_t exe[MAX_PATH]{};
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const auto dir = std::filesystem::path(exe).parent_path() / L"cmm_test_sdk_app.mods";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);

    auto& store = ModPersistenceStore::Instance();
    auto& registry = ModRegistry::Instance();
    store.Clear();
    store.SetDirectory(dir.wstring());
    registry.Clear();

    // 1. 构造并启动声明式 crimson::App，覆盖线程安全 Setting、绑定变量、SDK 托管值、多语言、提示、回调异常隔离、值裁剪与持久化。
    // 1. Build and start a declarative crimson::App covering thread-safe Setting, bound variables, SDK-owned values, localization, tooltips, exception containment, value clamping and persistence.
    crimson::Setting<bool> enabled{true};
    crimson::Setting<float> scale{1.5f};
    crimson::Setting<int> mode{0};
    crimson::Setting<std::string> label{"Alpha"};
    crimson::Setting<CrimsonColorRGBA> tint{CrimsonColorRGBA{10, 20, 30, 255}};

    int bool_changes = 0;
    bool last_bool = true;
    int clicks = 0;
    int empty_clicks = 0;
    int saves = 0;
    size_t saved_entry_count = 0;
    int resets = 0;

    {
        crimson::App app("sdk_app_test", "SDK App Test", "1.3.0", "Test Author");
        app.Description("English description")
           .LocalizedInfo("zho-cn", "SDK 应用测试", "中文描述")
           .Homepage("https://example.com/", "Home", "English summary")
           .LocalizedHomepage("zh-cn", "主页", "中文摘要")
           .EnableLogging(5, CRIMSON_LOG_INFO)
           .EnablePersistence()
           .OnSave([&] { ++saves; })
           .OnSaveEntries([&](const std::vector<crimson::OwnedConfigEntry>& entries) {
               saved_entry_count = entries.size();
           })
           .OnReset([&](const char*) { ++resets; });

        auto general = app.Tab("General", "General").Localized("zho-cn", "常规");
        auto sec = general.Section("Main", "Main").Localized("zho-cn", "主要");

        sec.Toggle("Enabled", "Enable", enabled)
           .Localized("zho-cn", "启用", "主开关")
           .Description("Master toggle")
           .Tooltip("Quick toggle")
           .Radial()
           .OnBoolChange([&](bool v) {
               ++bool_changes;
               last_bool = v;
           });

        sec.Slider("Scale", "Scale", scale, 0.25f, 5.0f, 0.25f, "%.2fx")
           .RequiresRestart();

        sec.Dropdown("Mode", "Mode", mode, {"Low", "Mid", "High"})
           .LocalizedOptions("zh-cn", {"低", "中", "高"});
        sec.Text("Label", "Label", label, 64);
        sec.Color("Tint", "Tint", tint);
        sec.IntSlider("OwnedCount", "Owned Count", 7, 0, 100);
        sec.Button("DoAction", "Run Action", "Go", [&] { ++clicks; });
        sec.Button("ThrowAction", "Throw Test", "Boom", [] { throw std::runtime_error("boom-contained"); });
        sec.EmptyRow("ClickRow", "Clickable Row", [&] { ++empty_clicks; });
        sec.MultiSelect("Flags", "Feature Flags", 5, {"A", "B", "C"});
        sec.RangeSlider("Window", "Spawn Window", 10.0f, 50.0f, 0.0f, 100.0f, 1.0f, true);
        sec.ProgressBar("LoadProgress", "Load Progress", 40.0f, 0.0f, 100.0f, "40%", CRIMSON_STATUS_OK);
        sec.Table("SummaryTable", "Summary", {"Metric", "Value"}, {{"Latency", "1.2 ms"}, {"State", "Ready"}})
           .CellStyles({CrimsonTableCellStyle{0, 1, {49, 186, 126, 255}}});
        sec.OpenFile("InputFile", "Config File", "", ".ini;.json");
        sec.Font("OverlayFont", "Overlay Font", "Auto");
        sec.ReorderItem("PriorityRow", "First Rule", true, 0, 2);
        sec.CustomRow("CustomMeter", "Custom Meter", 48.0f, true);
        sec.LongText("ChartHost", "Frame Time", "Live samples")
           .Chart(CRIMSON_CHART_LINE, {{"Frame ms", {16.6f, 16.5f}, 60, {249, 213, 152, 255}}});
        general.Action("QuickApply", "Quick Apply", VK_F7, 0, [&] { ++clicks; });

        APP_EXPECT(app.Start(GetModuleHandleW(nullptr)));
        APP_EXPECT(app.IsStarted());
        APP_EXPECT(app.IsEnabled());

        // 校验本地化名称、主页、页签与设置内容（英文与简体中文）。
        // Verify localized metadata, homepage, tabs and tab content (English and Simplified Chinese).
        registry.EnsureModListInfoLoaded("zho-cn");
        registry.EnsureModTabsLoaded(0, "zho-cn");
        registry.EnsureTabContentLoaded(0, 1, "zho-cn");
        std::vector<RegisteredMod> mods(1); APP_EXPECT(registry.GetModSnapshot(0, mods[0]));
        APP_EXPECT(mods.size() == 1);
        APP_EXPECT(mods[0].mod_name == "SDK 应用测试");
        APP_EXPECT(mods[0].mod_description == "中文描述");
        APP_EXPECT(mods[0].tabs.size() == 2);
        APP_EXPECT(mods[0].tabs[0].key == "__homepage__");
        APP_EXPECT(mods[0].tabs[0].title == "主页");
        APP_EXPECT(mods[0].tabs[1].title == "常规");
        APP_EXPECT(mods[0].tabs[1].sections.size() == 1);
        APP_EXPECT(mods[0].tabs[1].sections[0].title == "主要");
        APP_EXPECT(mods[0].tabs[1].sections[0].items.size() == 18);
        APP_EXPECT(mods[0].tabs[1].sections[0].items[0].title == "启用");
        APP_EXPECT(mods[0].tabs[1].sections[0].items[1].requires_restart == true);

        // 校验设置修改自动同步绑定变量、SDK 托管值与 OnBoolChange 回调。
        // Verify setting changes sync bound variables, SDK-owned values and OnBoolChange callbacks.
        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "Enabled", OwnedSettingValue::FromC(crimson::Value(false))));
        APP_EXPECT(enabled.Get() == false);
        APP_EXPECT(bool_changes == 1 && last_bool == false);
        APP_EXPECT(app.GetBool("General", "Enabled") == false);

        // 校验宿主拒绝非法值，且 SDK SetFloat/SetInt 自动拦截 NaN 或裁剪越界值。
        // Verify host rejects invalid values and SDK SetFloat/SetInt rejects NaN or clamps out-of-range values.
        APP_EXPECT(!registry.ApplySettingChange("sdk_app_test", "General", "Scale", OwnedSettingValue::FromC(crimson::Value(std::numeric_limits<float>::quiet_NaN()))));
        APP_EXPECT(!registry.ApplySettingChange("sdk_app_test", "General", "Scale", OwnedSettingValue::FromC(crimson::Value(999.0f))));
        app.SetFloat("General", "Scale", std::numeric_limits<float>::quiet_NaN(), false);
        APP_EXPECT(std::fabs(scale.Get() - 1.5f) < 0.001f);
        app.SetFloat("General", "Scale", 999.0f, false);
        APP_EXPECT(std::fabs(scale.Get() - 5.0f) < 0.001f);
        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "Scale", OwnedSettingValue::FromC(crimson::Value(2.75f))));
        APP_EXPECT(std::fabs(scale.Get() - 2.75f) < 0.001f);

        APP_EXPECT(!registry.ApplySettingChange("sdk_app_test", "General", "Mode", OwnedSettingValue::FromC(crimson::Value(99))));
        app.SetInt("General", "Mode", 99, false);
        APP_EXPECT(mode.Get() == 2);
        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "Mode", OwnedSettingValue::FromC(crimson::Value(2))));
        APP_EXPECT(mode.Get() == 2);

        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "Label", OwnedSettingValue::FromC(crimson::Value("Beta"))));
        APP_EXPECT(label.Get() == "Beta");

        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "Tint", OwnedSettingValue::FromC(crimson::Value(CrimsonColorRGBA{1, 2, 3, 4}))));
        const auto cur_tint = tint.Get();
        APP_EXPECT(cur_tint.r == 1 && cur_tint.g == 2 && cur_tint.b == 3 && cur_tint.a == 4);

        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "OwnedCount", OwnedSettingValue::FromC(crimson::Value(42))));
        APP_EXPECT(app.GetInt("General", "OwnedCount") == 42);

        // 校验按钮与空行点击只触发一次，且回调中抛出异常被 SDK 安全隔离而不崩溃（tab index 1 为 General）。
        // Verify button and empty row clicks fire once, and callback exceptions are contained safely without crashing (tab index 1 is General).
        APP_EXPECT(registry.InteractWithItem(0, 1, 0, 6, 0));
        APP_EXPECT(registry.NotifyItemActivated(0, 1, 0, 6));
        APP_EXPECT(clicks == 1);
        APP_EXPECT(!app.HasCallbackError());
        APP_EXPECT(registry.InteractWithItem(0, 1, 0, 7, 0));
        APP_EXPECT(app.HasCallbackError());
        APP_EXPECT(app.LastCallbackError() == "boom-contained");
        app.ClearCallbackError();
        APP_EXPECT(!app.HasCallbackError());
        APP_EXPECT(registry.NotifyItemActivated(0, 1, 0, 8));
        APP_EXPECT(empty_clicks == 1);

        // 保存到宿主持久化并校验 OnSave 与深拷贝 OnSaveEntries 回调。
        // Save to host persistence and verify OnSave and deep-copied OnSaveEntries callbacks.
        APP_EXPECT(registry.SaveMod(0));
        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "Mode", OwnedSettingValue::FromC(crimson::Value(1))));
        APP_EXPECT(saves == 1 && saved_entry_count > 0);

        // 修改后触发放弃，确认自动还原到上次保存快照。
        // Modify then discard, verifying automatic restore to the last saved snapshot.
        APP_EXPECT(registry.ApplySettingChange("sdk_app_test", "General", "OwnedCount", OwnedSettingValue::FromC(crimson::Value(99))));
        APP_EXPECT(app.GetInt("General", "OwnedCount") == 99);
        APP_EXPECT(registry.DiscardModChanges(0));
        APP_EXPECT(mode.Get() == 2);
        APP_EXPECT(app.GetInt("General", "OwnedCount") == 42);
        // 放弃修改后由界面重新加载页签内容，验证快照恢复后 UpdateProgressBar 等实时更新接口仍可用。
        // Reload tab content after discard as the UI does, verifying live updates like UpdateProgressBar work afterward.
        registry.EnsureTabContentLoaded(0, 1, "en");
        APP_EXPECT(registry.GetModSnapshot(0, mods[0]));
        APP_EXPECT(mods[0].tabs.size() == 2 && mods[0].tabs[1].sections.size() == 1);
        APP_EXPECT(mods[0].tabs[1].sections[0].items.size() > 2);
        APP_EXPECT(mods[0].tabs[1].sections[0].items[2].options == std::vector<std::string>({"Low", "Mid", "High"}));
        registry.EnsureTabContentLoaded(0, 1, "zho-cn");
        APP_EXPECT(registry.GetModSnapshot(0, mods[0]));
        APP_EXPECT(mods[0].tabs.size() == 2 && mods[0].tabs[1].sections.size() == 1);
        APP_EXPECT(mods[0].tabs[1].sections[0].items.size() > 2);
        APP_EXPECT(mods[0].tabs[1].sections[0].items[2].options == std::vector<std::string>({"低", "中", "高"}));
        APP_EXPECT(mode.Get() == 2);

        // 校验恢复默认值。
        // Verify reset to defaults.
        registry.ResetToDefaults(0, 1);
        APP_EXPECT(resets == 1);
        APP_EXPECT(enabled.Get() == true);
        APP_EXPECT(std::fabs(scale.Get() - 1.5f) < 0.001f);
        APP_EXPECT(mode.Get() == 0);
        APP_EXPECT(label.Get() == "Alpha");
        APP_EXPECT(app.GetInt("General", "OwnedCount") == 7);

        // 校验托管文件辅助、RAII IniDocument、RAII ManagedFile 与安全内存读取辅助。
        // Verify managed file helpers, RAII IniDocument, RAII ManagedFile and safe memory read helpers.
        APP_EXPECT(app.WriteModFile("state.txt", "hello-sdk"));
        APP_EXPECT(app.FileExists("state.txt"));
        std::string file_body;
        APP_EXPECT(app.ReadModFile("state.txt", file_body) && file_body == "hello-sdk");
        {
            crimson::ManagedFile mf(app.Client(), "sdk_app_test", "state.txt", CRIMSON_FILE_READ);
            APP_EXPECT(static_cast<bool>(mf) && mf.Size() == 9);
        }
        {
            crimson::IniDocument ini(app.Client(), "[Section]\r\nKey=Val\r\n");
            std::string got;
            APP_EXPECT(static_cast<bool>(ini) && ini.Get("Section", "Key", got) && got == "Val");
            APP_EXPECT(ini.Set("Section", "Key", "Updated"));
            APP_EXPECT(ini.Get("Section", "Key", got) && got == "Updated");
        }
        APP_EXPECT(app.RemoveModFile("state.txt"));
        APP_EXPECT(!app.FileExists("state.txt"));

        int sample_value = 123456;
        int read_back = 0;
        APP_EXPECT(app.Client().IsMemoryReadable(&sample_value, sizeof(sample_value)));
        APP_EXPECT(app.Client().ReadMemory(&sample_value, read_back) && read_back == 123456);

        // 校验进度条实时更新、图表采样追加与叠加层/知识弹窗接口。
        // Verify live progress bar updates, chart sample pushing, and overlay/knowledge popup helpers.
        APP_EXPECT(app.UpdateProgressBar("General", "LoadProgress", 85.0f, "85%", CRIMSON_STATUS_WARNING));
        APP_EXPECT(app.PushChartSample("General", "ChartHost", 0, 16.4f));
        APP_EXPECT(app.SetOverlay("test_overlay", "Test Overlay", [](const CrimsonOverlayRenderContext&) {}, 10, true));
        APP_EXPECT(app.SetOverlayEnabled("test_overlay", false));
        APP_EXPECT(app.RemoveOverlay("test_overlay"));

        // 校验简化 Toast 提交（自动选择 SHORT / PANEL 样式）。
        // Verify simplified Toast submission (automatic SHORT and PANEL style selection).
        const auto t1 = app.Toast("Short notice");
        const auto t2 = app.Toast("Panel body", "Panel Title");
        APP_EXPECT(t1 != 0 && t2 != 0);

        app.Stop();
        APP_EXPECT(!app.IsStarted());
    }

    // 2. 新会话：创建全新 crimson::App，验证 Start() 自动从宿主持久化恢复所有保存值。
    // 2. New session: create a fresh crimson::App and verify Start() restores all persisted values automatically.
    {
        std::atomic<bool> restored_enabled{true};
        std::atomic<float> restored_scale{1.5f};
        std::atomic<int> restored_mode{0};
        std::string restored_label = "Alpha";
        CrimsonColorRGBA restored_tint{10, 20, 30, 255};

        crimson::App app2("sdk_app_test", "SDK App Test", "1.3.0", "Test Author");
        app2.EnablePersistence();
        auto sec2 = app2.Tab("General", "General").Section("Main", "Main");
        sec2.Toggle("Enabled", "Enable", restored_enabled);
        sec2.Slider("Scale", "Scale", restored_scale, 0.25f, 5.0f);
        sec2.Dropdown("Mode", "Mode", restored_mode, {"Low", "Mid", "High"});
        sec2.Text("Label", "Label", restored_label, 64);
        sec2.Color("Tint", "Tint", restored_tint);
        sec2.IntSlider("OwnedCount", "Owned Count", 7, 0, 100);

        APP_EXPECT(app2.Start(GetModuleHandleW(nullptr)));
        APP_EXPECT(restored_enabled.load() == false);
        APP_EXPECT(std::fabs(restored_scale.load() - 2.75f) < 0.001f);
        APP_EXPECT(restored_mode.load() == 2);
        APP_EXPECT(restored_label == "Beta");
        APP_EXPECT(restored_tint.r == 1 && restored_tint.g == 2 && restored_tint.b == 3 && restored_tint.a == 4);
        APP_EXPECT(app2.GetInt("General", "OwnedCount") == 42);
        APP_EXPECT(app2.Mod().GetStoredInt("General", "OwnedCount", 0) == 42);
        APP_EXPECT(app2.Mod().GetStoredString("General", "Label") == "Beta");

        app2.Stop();
    }

    for (bool use_host : {true, false}) {
        registry.Clear();
        store.Clear();
        const char* id = use_host ? "sdk_save_host" : "sdk_save_callback";
        crimson::Setting<bool> active{true};
        int saved = 0;
        bool reject = false;
        crimson::App app(id, "Save failure");
        if (use_host) app.EnablePersistence();
        app.OnSave([&] {
            if (reject) throw std::runtime_error("write failed");
            ++saved;
        });
        app.Tab("general", "General").Section("main", "Main").Toggle("active", "Active", active);
        APP_EXPECT(app.Start(GetModuleHandleW(nullptr)));
        registry.EnsureModTabsLoaded(0, "eng");
        registry.EnsureTabContentLoaded(0, 0, "eng");
        APP_EXPECT(registry.SaveMod(0) && saved == 1);
        auto edit = [&] {
            return registry.ApplySettingChange(id, "general", "active", OwnedSettingValue::FromC(crimson::Value(false)));
        };
        APP_EXPECT(edit() && !active.Get());
        const auto temporary = std::filesystem::path(store.PathFor(id) + L".tmp");
        if (use_host) APP_EXPECT(std::filesystem::create_directory(temporary, ec));
        else reject = true;
        APP_EXPECT(!registry.SaveMod(0) && registry.HasUnsavedChanges(0));
        APP_EXPECT(saved == 1 && app.HasCallbackError() == !use_host);
        APP_EXPECT(registry.DiscardModChanges(0) && active.Get());
        if (use_host) APP_EXPECT(std::filesystem::remove(temporary, ec));
        reject = false;
        registry.EnsureTabContentLoaded(0, 0, "eng");
        APP_EXPECT(edit() && registry.SaveMod(0) && saved == 2 && !registry.HasUnsavedChanges(0));
        app.Stop();
    }

    registry.Clear();
    store.Clear();
    std::filesystem::remove_all(dir, ec);
    std::printf("[PASS] TestSdkApp\n");
    return 0;
}
