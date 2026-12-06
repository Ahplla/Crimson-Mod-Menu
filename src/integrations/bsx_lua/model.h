#pragma once
#include "crimson_mod_menu.hpp"
#include <bsx/status.h>
#include <service.h>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace cmm::bsx_lua {
// 原生标识只用于当前实例的动作；菜单键使用内容身份以便重载后保留收藏。
// Native IDs route actions only to the current instance; menu keys use content identities to preserve favorites across reloads.
struct Row {
    std::string key, title, text, description, section, ini_key;
    std::uint64_t panel{}, widget{};
    std::uint32_t kind{};
    std::uint32_t list_version{};
    bool ini{};
    bool radial_hide{};
    // 下拉或列表未选中项（C 侧为 -1）对应的前置占位偏移，提交时需减去该偏移。
    // Leading sentinel offset for unselected combo or listbox items (-1 on the C side), subtracted on submission.
    std::int32_t option_offset{};
    CrimsonModSettingItem item{};
    std::vector<std::string> labels;
    std::vector<const char*> options;
    void Bind();
};
struct Page {
    std::string key, title;
    std::deque<Row> rows;
    std::vector<CrimsonModSettingItem> items;
    CrimsonModSection section{};
    void Bind();
};
struct Model {
    std::string name, version;
    std::uint64_t revision{};
    std::vector<std::unique_ptr<Page>> pages;
    std::vector<CrimsonModTabDescriptor> tabs;
    void Bind();
};
std::string Identity(const std::string& value);
std::uint64_t Hash(const void* data, std::size_t size, std::uint64_t seed = 14695981039346656037ull);
bool IsHud(const bsx_lua_ui_panel_v5& panel);
std::unique_ptr<Page> ConvertPanel(const bsx_lua_ui_panel_v5& panel,
    const bsx_lua_ui_service_v5& service, std::uint32_t duplicate, std::uint64_t& revision);
std::unique_ptr<Page> ConvertSettings(const std::string& folder,
    const bsx_lua_settings_service_v1& service, std::uint64_t& revision);
}
