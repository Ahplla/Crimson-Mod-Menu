#include "adapter.h"
#include "bridge_installer.h"
#include "model.h"
#ifndef BSX_OVERLAY_STATE_SERVICE_V1_DEFINED
#define BSX_OVERLAY_STATE_SERVICE_V1_DEFINED
#endif
#include <bsx/external_menu.h>
#include <windows.h>
#include <filesystem>
#include <map>
#include <cstdio>
#include <cstring>
#include <thread>

#define CHECK(x) do { if (!(x)) { std::printf("[FAIL] BSX adapter line %d: %s\n", __LINE__, #x); return 1; } } while (false)
namespace {
using namespace cmm::bsx_lua;
std::map<std::string, CrimsonModRegistration> registrations;
std::vector<bsx_lua_ui_panel_v5> panels;
unsigned actions{}, writes{}, refreshes{}, managed{}, reports{};
std::uint64_t lastWidget{};
std::vector<std::uint64_t> delivered;
bool lastBool{};
std::int32_t lastInt{};
bool available = true, validVersion = true, refuseWrites = false, largeList = false;
std::string iniValue = "original";
std::string lastText;
int Register(const CrimsonModRegistration* r) { registrations[r->mod_id] = *r; return 1; }
int Unregister(const char* id) { registrations.erase(id); return 1; }
std::size_t Snapshot(void*, bsx_lua_ui_panel_v5* out, std::size_t count) {
    for (std::size_t i = 0; out && i < std::min(count, panels.size()); ++i) out[i] = panels[i];
    return panels.size();
}
int Action(void*, std::uint64_t, std::uint64_t widget, std::uint32_t, std::uint8_t boolean, float, std::int32_t intVal, const char* text, const float*) {
    delivered.push_back(widget);
    ++actions; lastWidget = widget; lastBool = boolean != 0; lastInt = intVal; lastText = text ? text : ""; return 1;
}
int Items(void*, std::uint64_t, std::uint64_t, std::uint32_t* version, char* out, std::size_t capacity, std::size_t* bytes) {
    if (largeList) {
        std::string options;
        for (unsigned i = 0; i < 257; ++i) { options += std::to_string(i); options += '\0'; }
        options += '\0'; *version = 7; *bytes = options.size();
        if (out && capacity >= options.size()) std::memcpy(out, options.data(), options.size());
        return 1;
    }
    constexpr char options[] = "Weapons\x1fSword\0Armour\x1fShield\0\0";
    *version = 7; *bytes = sizeof(options);
    if (out && capacity >= sizeof(options)) std::memcpy(out, options, sizeof(options));
    return 1;
}
bsx_lua_ui_service_v5 ui{sizeof(ui), 5, nullptr, Snapshot, Action, Items};
std::uint32_t Entries(void*, const char* folder, bsx_lua_setting_entry_v1* out, std::uint32_t capacity) {
    if (std::string(folder) != "ini_only") return 0;
    if (out && capacity) {
        *out = {}; strcpy_s(out->section, "General"); strcpy_s(out->key, "Value"); strcpy_s(out->value, iniValue.c_str());
    }
    return 1;
}
std::int32_t SetEntry(void*, const char* folder, const char* section, const char* key, const char* value) {
    if (refuseWrites) return BSX_E_ARGS;
    if (std::string(folder) != "ini_only" || std::string(section) != "General" || std::string(key) != "Value") return BSX_E_ARGS;
    ++writes; iniValue = value; return BSX_OK;
}
bsx_lua_settings_service_v1 settings{sizeof(settings), 1, nullptr, Entries, SetEntry};
bsx_status_service_v1 status{sizeof(status), 1, [] { return 1u; }, [](std::uint32_t i, bsx_status_row_v1* out) {
    if (i) return BSX_E_NOT_FOUND;
    *out = {}; out->state = BSX_PLUGIN_LOADED; strcpy_s(out->file, "scripts/ini_only"); strcpy_s(out->name, "INI Only"); return BSX_OK;
}};
std::map<std::string, std::uint32_t> radial;
int Radial(const char*, const char* tab, const char* key, std::uint32_t flags) {
    radial[std::string(tab) + "\n" + key] = flags; return 1;
}
void* Lookup(const char* name) {
    if (!available) return nullptr;
    ui.api_version = validVersion ? 5 : 99;
    if (std::string(name) == BSX_LUA_UI_SERVICE_V5) return &ui;
    if (std::string(name) == BSX_LUA_SETTINGS_SERVICE) return &settings;
    if (std::string(name) == "BSX.Status/1") return &status;
    return nullptr;
}
}
int main() {
    CrimsonModMenuApiV1 api{}; api.api_version = 1; api.struct_size = sizeof(api);
    api.register_mod = Register; api.unregister_mod = Unregister;
    api.refresh = [](const char*, const char*, CrimsonRefreshScope) { ++refreshes; return 1; };
    api.set_tab_managed = [](const char*, const char*, int) { ++managed; return 1; };
    api.update_tab_content = [](const char*, const char*, const CrimsonModTabContent*) { ++refreshes; return 1; };
    api.log_mod_message = [](const char*, CrimsonLogLevel, const char*, const char*) { ++reports; return 1; };
    api.set_item_radial = Radial;
    Adapter adapter(api);
    panels.resize(2);
    auto& panel = panels[0]; panel.panel_id = 10;
    strcpy_s(panel.owner, "damage"); strcpy_s(panel.title, "Damage"); panel.widget_count = 4;
    panel.widgets[0].widget_id = 11; panel.widgets[0].kind = BSX_LUA_UI_CHECKBOX; strcpy_s(panel.widgets[0].label, "Enable");
    panel.widgets[1].widget_id = 12; panel.widgets[1].kind = BSX_LUA_UI_BUTTON; strcpy_s(panel.widgets[1].label, "Save INI");
    panel.widgets[2].widget_id = 13; panel.widgets[2].kind = BSX_LUA_UI_LISTBOX;
    panel.widgets[2].list_count = 2; panel.widgets[2].list_version = 7; strcpy_s(panel.widgets[2].label, "Items");
    panel.widgets[3].widget_id = 14; panel.widgets[3].kind = BSX_LUA_UI_INPUT_TEXT; strcpy_s(panel.widgets[3].label, "Name");
    panels[1] = panel; strcpy_s(panels[1].owner, "hud"); panels[1].widgets[0].kind = BSX_LUA_UI_HUD_CONFIG; panels[1].widgets[0].bool_value = 1;
    adapter.Poll(Lookup);
    CHECK(registrations.size() == 2 && managed == 2);
    auto reg = registrations.at("bsx_" + Identity("damage"));
    CrimsonModTabList tabs{}; CHECK(reg.get_tabs("eng", &tabs, reg.user_data) && tabs.tab_count == 1);
    const std::string tab = tabs.tabs[0].key;
    CrimsonModTabContent content{}; CHECK(reg.get_tab_content(tab.c_str(), "eng", &content, reg.user_data));
    CHECK(content.sections[0].item_count == 4);
    const auto* items = content.sections[0].items;
    CHECK(items[0].control_type == CRIMSON_CONTROL_TOGGLE && items[1].control_type == CRIMSON_CONTROL_BUTTON);
    CHECK(items[2].constraints.option_count == 2 && std::string(items[2].constraints.options[0]) == "Weapons & Sword");
    const std::string toggleKey = items[0].key, buttonKey = items[1].key, listKey = items[2].key, textKey = items[3].key;
    CHECK(radial[tab + "\n" + toggleKey] == 0 && radial[tab + "\n" + buttonKey] == 0);
    CHECK(radial[tab + "\n" + textKey] == CRIMSON_RADIAL_HIDE);
    panel.widgets[3].kind = BSX_LUA_UI_MULTILINE; adapter.Poll(Lookup);
    CHECK(radial.at(tab + "\n" + textKey) == CRIMSON_RADIAL_HIDE);
    panel.widgets[3].kind = BSX_LUA_UI_TEXT; panel.widgets[3].text_value[0] = '\0'; adapter.Poll(Lookup);
    CHECK(radial.at(tab + "\n" + textKey) == CRIMSON_RADIAL_HIDE);
    panel.widgets[3].kind = BSX_LUA_UI_INPUT_TEXT; adapter.Poll(Lookup);
    const auto before = refreshes; adapter.Poll(Lookup); CHECK(refreshes == before);
    auto value = crimson::Value(true);
    reg.on_setting_changed(tab.c_str(), toggleKey.c_str(), &value, reg.user_data);
    CHECK(actions == 0); adapter.Poll(Lookup); CHECK(actions == 1 && lastWidget == 11);
    CHECK(lastBool == true);
    reg.on_button_clicked(tab.c_str(), buttonKey.c_str(), reg.user_data);
    adapter.Poll(Lookup); CHECK(actions == 2 && lastWidget == 12);
    char borrowed[] = "copied"; value = crimson::Value(borrowed);
    reg.on_setting_changed(tab.c_str(), textKey.c_str(), &value, reg.user_data); borrowed[0] = 'X';
    adapter.Poll(Lookup); CHECK(lastText == "copied");
    CHECK(actions == 3);
    // 连续编辑同一设置时保留最新值，旧值不会被误提交。
    // Repeated edits to the same setting coalesce to the newest value so stale values are not submitted.
    value = crimson::Value(true); reg.on_setting_changed(tab.c_str(), toggleKey.c_str(), &value, reg.user_data);
    value = crimson::Value(false); reg.on_setting_changed(tab.c_str(), toggleKey.c_str(), &value, reg.user_data);
    panel.widgets[0].bool_value = 1; adapter.Poll(Lookup);
    CHECK(actions == 4 && lastBool == false);
    // 未选中列表（C 侧 int_value = -1）显示前置占位项，选择真实项时按 0 基索引提交给 BSX。
    // An unselected listbox (C int_value = -1) prepends a sentinel and submits real selections as 0-based indices to BSX.
    panel.widgets[2].int_value = -1;
    adapter.Poll(Lookup);
    CHECK(reg.get_tab_content(tab.c_str(), "eng", &content, reg.user_data));
    CHECK(content.sections[0].items[2].current_value.int_val == 0 &&
        content.sections[0].items[2].constraints.option_count == 3 &&
        std::string(content.sections[0].items[2].constraints.options[0]) == "None" &&
        std::string(content.sections[0].items[2].constraints.options[1]) == "Weapons & Sword");
    value = crimson::Value(2); reg.on_setting_changed(tab.c_str(), listKey.c_str(), &value, reg.user_data);
    adapter.Poll(Lookup); CHECK(actions == 5 && lastWidget == 13 && lastInt == 1);
    panel.widgets[2].int_value = 0; adapter.Poll(Lookup);
    value = crimson::Value(1); reg.on_setting_changed(tab.c_str(), listKey.c_str(), &value, reg.user_data);
    const auto beforeListChange = actions; panel.widgets[2].list_version = 8;
    adapter.Poll(Lookup); CHECK(actions == beforeListChange);
    panel.widgets[2].list_version = 7;
    adapter.Poll(Lookup);
    // InteractWithItem 会为每个按钮额外发送 NONE 变更，仍应各保留一次点击。
    // InteractWithItem also sends a NONE change for each button. Preserve both clicks once each.
    const auto click = [&] {
        reg.on_button_clicked(tab.c_str(), buttonKey.c_str(), reg.user_data);
        CrimsonSettingValue none{};
        none.type = CRIMSON_VALUE_NONE;
        reg.on_setting_changed(tab.c_str(), buttonKey.c_str(), &none, reg.user_data);
    };
    delivered.clear();
    click(); click(); adapter.Poll(Lookup);
    CHECK((delivered == std::vector<std::uint64_t>{12, 12}));
    delivered.clear();
    value = crimson::Value(true); reg.on_setting_changed(tab.c_str(), toggleKey.c_str(), &value, reg.user_data);
    click();
    value = crimson::Value(false); reg.on_setting_changed(tab.c_str(), toggleKey.c_str(), &value, reg.user_data);
    adapter.Poll(Lookup);
    CHECK((delivered == std::vector<std::uint64_t>{11, 12, 11}) && !lastBool);

    // 占位项变化时保留显示快照中选定的提供方索引。
    // Keep the provider index selected in the displayed snapshot across a sentinel change.
    panel.widgets[2].int_value = -1;
    adapter.Poll(Lookup);
    value = crimson::Value(1);
    auto count = actions;
    reg.on_setting_changed(tab.c_str(), listKey.c_str(), &value, reg.user_data);
    panel.widgets[2].int_value = 0;
    adapter.Poll(Lookup);
    CHECK(actions == count + 1 && lastWidget == 13 && lastInt == 0);
    reg.on_setting_changed(tab.c_str(), listKey.c_str(), &value, reg.user_data);
    panel.widgets[2].int_value = -1;
    adapter.Poll(Lookup);
    CHECK(actions == count + 2 && lastInt == 1);

    // 快照改变且队列中有点击时，只发布一次描述符。
    // A changed snapshot plus a queued click must publish its descriptors only once.
    panel.widgets[0].bool_value = !panel.widgets[0].bool_value;
    const auto publishes = refreshes;
    click();
    adapter.Poll(Lookup);
    CHECK(refreshes == publishes + 1);
    adapter.Poll(Lookup);
    CHECK(refreshes == publishes + 2);

    const auto previous = actions; panel.panel_id = 20; panel.widgets[0].widget_id = 21;
    adapter.Poll(Lookup); CHECK(actions == previous);
    CHECK(reg.get_tabs("eng", &tabs, reg.user_data) && tab == tabs.tabs[0].key);
    auto ini = registrations.at("bsx_" + Identity("ini_only"));
    CHECK(ini.get_tab_content("settings", "eng", &content, ini.user_data));
    const std::string iniKey = content.sections[0].items[0].key;
    refuseWrites = true; value = crimson::Value("refused");
    ini.on_setting_changed("settings", iniKey.c_str(), &value, ini.user_data);
    adapter.Poll(Lookup); CHECK(writes == 0 && iniValue == "original" && reports == 1);
    refuseWrites = false;
    value = crimson::Value("updated"); ini.on_setting_changed("settings", iniKey.c_str(), &value, ini.user_data);
    adapter.Poll(Lookup); CHECK(writes == 1 && iniValue == "updated");
    refuseWrites = true; value = crimson::Value("refused again");
    ini.on_setting_changed("settings", iniKey.c_str(), &value, ini.user_data);
    adapter.Poll(Lookup); CHECK(writes == 1 && iniValue == "updated" && reports == 2);
    refuseWrites = false;
    ui.struct_size = sizeof(ui) - sizeof(void*); adapter.Poll(Lookup); CHECK(registrations.size() == 1);
    ui.struct_size = sizeof(ui); adapter.Poll(Lookup); CHECK(registrations.size() == 2);
    validVersion = false; adapter.Poll(Lookup); CHECK(registrations.size() == 1);
    available = false; adapter.Poll(Lookup); CHECK(registrations.empty());
    CHECK(!reg.get_tabs("eng", &tabs, reg.user_data));
    available = true; validVersion = true; adapter.Poll(Lookup); CHECK(registrations.size() == 2);
    // 大列表用例先选中第一项，再单独验证未选中时的占位项。
    // Start with the first item selected, then verify the large list's unselected sentinel separately.
    largeList = true;
    panel.widgets[2].int_value = 0;
    panel.widgets[2].list_count = 258;
    adapter.Poll(Lookup);
    CHECK(reg.get_tab_content(tab.c_str(), "eng", &content, reg.user_data));
    CHECK(content.sections[0].items[2].control_type == CRIMSON_CONTROL_LONG_TEXT &&
        content.sections[0].items[2].constraints.option_count == 0);
    panel.widgets[2].list_count = 257; adapter.Poll(Lookup);
    CHECK(reg.get_tab_content(tab.c_str(), "eng", &content, reg.user_data));
    CHECK(content.sections[0].items[2].control_type == CRIMSON_CONTROL_DROPDOWN &&
        content.sections[0].items[2].constraints.option_count == 257);
    panel.widgets[2].int_value = -1; adapter.Poll(Lookup);
    CHECK(reg.get_tab_content(tab.c_str(), "eng", &content, reg.user_data));
    const auto& large = content.sections[0].items[2];
    CHECK(large.constraints.option_count == 258 && std::string(large.constraints.options[257]) == "256");
    value = crimson::Value(257);
    reg.on_setting_changed(tab.c_str(), large.key, &value, reg.user_data);
    adapter.Poll(Lookup); CHECK(lastWidget == 13 && lastInt == 256);
    panel.widgets[2].int_value = 0;
    largeList = false; panel.widgets[2].list_count = 2;
    panels.resize(8);
    for (std::size_t i = 1; i < panels.size(); ++i) { panels[i] = panels[0]; panels[i].panel_id += i; }
    adapter.Poll(Lookup);
    CHECK(reg.get_tabs("eng", &tabs, reg.user_data) && tabs.tab_count == 7);
    CHECK(reg.get_tab_content("more_panels", "eng", &content, reg.user_data) && content.sections[0].item_count == 10);
    // 控件类型变化后，第二个页签也需要注册新的键。
    // The second tab also needs its new key registered after a widget changes kind.
    const std::string second = tabs.tabs[1].key;
    radial.clear();
    panels[1].widgets[0].kind = BSX_LUA_UI_INPUT_TEXT;
    adapter.Poll(Lookup);
    CHECK(reg.get_tab_content(second.c_str(), "eng", &content, reg.user_data));
    const auto changedKey = second + "\n" + content.sections[0].items[0].key;
    CHECK(radial.count(changedKey) && radial.at(changedKey) == CRIMSON_RADIAL_HIDE);
    const auto beforeOverflow = actions;
    const auto beforeReports = reports;
    for (unsigned i = 0; i < 257; ++i) click();
    adapter.Poll(Lookup);
    CHECK(actions == beforeOverflow + 256 && reports == beforeReports + 1);
    adapter.Stop(); CHECK(registrations.empty());
    reg.on_setting_changed(tab.c_str(), toggleKey.c_str(), &value, reg.user_data);
    reg.on_button_clicked(tab.c_str(), buttonKey.c_str(), reg.user_data);
    adapter.Poll(Lookup); CHECK(registrations.empty());

    // 验证配套 BSX 插件 CrimsonModMenu.BsxBridge.dll：优先走 BSX.ExternalMenu.Host/1，缺失时回退到 register_service
    // Verify the companion BSX plugin CrimsonModMenu.BsxBridge.dll: prefers BSX.ExternalMenu.Host/1 and falls back to register_service
    wchar_t exePath[MAX_PATH]{};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    CHECK(exeLen > 0 && exeLen < MAX_PATH);
    const auto bridgePath = std::filesystem::path(exePath).parent_path() / L"CrimsonModMenu.BsxBridge.dll";
    HMODULE bridgeMod = LoadLibraryW(bridgePath.c_str());
    CHECK(bridgeMod != nullptr);
    if (bridgeMod) {
        using QueryFn = const bsx_plugin_info* (*)();
        using LoadFn = int (*)(const bsx_interface*);
        using UnloadFn = void (*)();
        auto queryFn = reinterpret_cast<QueryFn>(GetProcAddress(bridgeMod, "bsx_plugin_query"));
        auto loadFn = reinterpret_cast<LoadFn>(GetProcAddress(bridgeMod, "bsx_plugin_load"));
        auto unloadFn = reinterpret_cast<UnloadFn>(GetProcAddress(bridgeMod, "bsx_plugin_unload"));
        CHECK(queryFn && loadFn && unloadFn);
        const bsx_plugin_info* pinfo = queryFn ? queryFn() : nullptr;
        CHECK(pinfo && pinfo->api_version == BSX_API_VERSION && std::strcmp(pinfo->name, "CrimsonModMenu.BsxBridge") == 0);

        static unsigned hostRegCalls = 0, hostUnregCalls = 0, rawRegCalls = 0;
        static bsx_external_menu_registration capturedReg{};
        static bool exposeHost = true;
        static const bsx_overlay_state_service_v1* capturedRaw = nullptr;
        static bsx_external_menu_host_service_v1 mockHost{
            sizeof(mockHost),
            BSX_EXTERNAL_MENU_HOST_VERSION,
            [](bsx_plugin*, const bsx_external_menu_registration* r) -> bsx_result {
                ++hostRegCalls;
                if (r) capturedReg = *r;
                return BSX_OK;
            },
            [](bsx_plugin*) -> bsx_result {
                ++hostUnregCalls;
                return BSX_OK;
            }
        };
        bsx_interface mockBsx{};
        mockBsx.struct_size = sizeof(mockBsx);
        mockBsx.api_version = BSX_API_VERSION;
        mockBsx.self = reinterpret_cast<bsx_plugin*>(0x1234);
        mockBsx.get_service = [](const char* name) -> void* {
            if (exposeHost && name && std::strcmp(name, BSX_EXTERNAL_MENU_HOST_SERVICE) == 0) return &mockHost;
            return nullptr;
        };
        mockBsx.register_service = [](bsx_plugin*, const char* name, void* ptr) -> bsx_result {
            if (name && std::strcmp(name, BSX_EXTERNAL_MENU_STATE_SERVICE_V1) == 0) {
                ++rawRegCalls;
                capturedRaw = static_cast<const bsx_overlay_state_service_v1*>(ptr);
                return BSX_OK;
            }
            return BSX_E_ARGS;
        };

        exposeHost = true;
        CHECK(loadFn(&mockBsx) == 1);
        CHECK(hostRegCalls == 1 && rawRegCalls == 0 && capturedReg.is_open != nullptr);
        CHECK(capturedReg.is_open(capturedReg.context) == 0);
        unloadFn();
        CHECK(hostUnregCalls == 1);

        exposeHost = false;
        CHECK(loadFn(&mockBsx) == 1);
        CHECK(rawRegCalls == 1 && capturedRaw != nullptr && capturedRaw->is_open != nullptr);
        CHECK(capturedRaw->is_open(capturedRaw->context) == 0);
        unloadFn();
        CHECK(hostUnregCalls == 1);

        FreeLibrary(bridgeMod);
    }

    // 验证内存解压与自动安装逻辑：无 BSX 目录时不创建；存在 BSX/plugins 时解压校验写入，再次调用保持幂等
    // Verify in-memory decompression and auto-install: skips when BSX is absent, installs & verifies when BSX/plugins exists, and is idempotent afterward
    const auto tempRoot = std::filesystem::temp_directory_path() / L"cmm_bsx_bridge_install_test";
    std::error_code ec;
    std::filesystem::remove_all(tempRoot, ec);
    std::filesystem::create_directories(tempRoot, ec);
    CHECK(EnsureBsxBridgeInstalled(tempRoot) == BridgeInstallStatus::BxsNotPresent);
    CHECK(!std::filesystem::exists(tempRoot / L"BSX", ec));
    std::filesystem::create_directories(tempRoot / L"BSX" / L"plugins", ec);
    CHECK(EnsureBsxBridgeInstalled(tempRoot) == BridgeInstallStatus::Installed);
    CHECK(std::filesystem::exists(tempRoot / L"BSX" / L"plugins" / L"CrimsonModMenu.BsxBridge.dll", ec));
    CHECK(EnsureBsxBridgeInstalled(tempRoot) == BridgeInstallStatus::AlreadyUpToDate);
    std::filesystem::remove_all(tempRoot, ec);

    std::puts("[PASS] BSX conversion, wheel policy, heap snapshots, HUD filter, list items, queued copies, reload identities, INI writes, ABI rejection, companion bridge auto-install and cleanup");
    return 0;
}
