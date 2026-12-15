#include "model.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>

namespace cmm::bsx_lua {
namespace {
template <std::size_t N> std::string Text(const char (&s)[N]) { return {s, strnlen(s, N)}; }
bool LayoutOnly(std::uint32_t kind) {
    switch (kind) {
    case BSX_LUA_UI_SEPARATOR: case BSX_LUA_UI_SAME_LINE: case BSX_LUA_UI_END_SECTION:
    case BSX_LUA_UI_HUD_CONFIG: case BSX_LUA_UI_TAB_BAR: case BSX_LUA_UI_END_TAB_ITEM:
    case BSX_LUA_UI_END_TAB_BAR: case BSX_LUA_UI_END_TREE_NODE: case BSX_LUA_UI_BEGIN_TABLE:
    case BSX_LUA_UI_TABLE_ROW: case BSX_LUA_UI_END_TABLE: case BSX_LUA_UI_BEGIN_CHILD:
    case BSX_LUA_UI_END_CHILD: case BSX_LUA_UI_SET_WIDTH: case BSX_LUA_UI_PUSH_STYLE_COLOR:
    case BSX_LUA_UI_POP_STYLE_COLOR: return true;
    default: return false;
    }
}
void ParseOptions(Row& row, const char* data, std::size_t size) {
    for (std::size_t pos = 0; pos < size && data[pos]; ) {
        const auto length = strnlen(data + pos, size - pos);
        if (length == size - pos) break;
        std::string label(data + pos, length);
        const auto category = label.find('\x1f');
        if (category != std::string::npos) label.replace(category, 1, " & ");
        row.labels.push_back(std::move(label));
        pos += length + 1;
    }
}
}
std::uint64_t Hash(const void* data, std::size_t size, std::uint64_t hash) {
    for (std::size_t i = 0; i < size; ++i) hash = (hash ^ static_cast<const unsigned char*>(data)[i]) * 1099511628211ull;
    return hash;
}
std::string Identity(const std::string& value) {
    char out[24]{};
    std::snprintf(out, sizeof(out), "%016llx", static_cast<unsigned long long>(Hash(value.data(), value.size())));
    return out;
}
void Row::Bind() {
    item.key = key.c_str(); item.title = title.c_str(); item.description = description.c_str();
    if (item.current_value.type == CRIMSON_VALUE_STRING) item.current_value.str_val = text.c_str();
    item.default_value = item.current_value;
    if (item.control_type == CRIMSON_CONTROL_LONG_TEXT) item.description = text.c_str();
    options.clear();
    for (const auto& label : labels) options.push_back(label.c_str());
    item.constraints.options = options.data();
    item.constraints.option_count = static_cast<std::uint32_t>(options.size());
}
void Page::Bind() {
    items.clear(); items.reserve(rows.size());
    for (auto& row : rows) { row.Bind(); items.push_back(row.item); }
    section = {"content", title.c_str(), items.data(), static_cast<std::uint32_t>(items.size()), 0, 0, {0, 0}};
}
void Model::Bind() {
    // 宿主最多显示七个页签；第七个页签收纳其余面板并保留各自的动作身份。
    // The host displays at most seven tabs; collect remaining panels in the seventh while preserving action identities.
    if (pages.size() >= 7 && pages[6]->key != "more_panels") {
        auto more = std::make_unique<Page>(); more->key = "more_panels"; more->title = "More panels";
        for (std::size_t i = 6; i < pages.size(); ++i) {
            auto& heading = more->rows.emplace_back();
            heading.key = pages[i]->key + "_heading"; heading.title = pages[i]->title; heading.text = pages[i]->title;
            heading.item = crimson::LongText(nullptr, nullptr, nullptr);
            for (auto& row : pages[i]->rows) {
                row.key = pages[i]->key + "_" + row.key;
                more->rows.push_back(std::move(row));
            }
        }
        pages.resize(6); pages.push_back(std::move(more));
    }
    tabs.clear();
    for (auto& page : pages) { page->Bind(); tabs.push_back({page->key.c_str(), page->title.c_str()}); }
}
bool IsHud(const bsx_lua_ui_panel_v5& panel) {
    for (std::uint32_t i = 0; i < std::min(panel.widget_count, 128u); ++i)
        if (panel.widgets[i].kind == BSX_LUA_UI_HUD_CONFIG && panel.widgets[i].bool_value) return true;
    return false;
}
std::unique_ptr<Page> ConvertPanel(const bsx_lua_ui_panel_v5& panel,
    const bsx_lua_ui_service_v5& service, std::uint32_t duplicate, std::uint64_t& revision) {
    auto page = std::make_unique<Page>();
    page->title = Text(panel.title);
    page->key = "panel_" + Identity(page->title + "\n" + std::to_string(duplicate));
    revision = Hash(&panel, sizeof(panel), revision);
    std::unordered_map<std::string, unsigned> occurrences;
    for (std::uint32_t i = 0; i < std::min(panel.widget_count, 128u); ++i) {
        const auto& widget = panel.widgets[i];
        // 工具提示属于前一个控件；布局项与 HUD 配置不能单独成为菜单行。
        // Tooltips belong to the preceding control; layout and HUD configuration cannot become standalone menu rows.
        if (LayoutOnly(widget.kind) && widget.kind != BSX_LUA_UI_TOOLTIP) continue;
        if (widget.kind == BSX_LUA_UI_TOOLTIP && !page->rows.empty()) {
            page->rows.back().description = Text(widget.text_value);
            if (page->rows.back().description.empty()) page->rows.back().description = Text(widget.label);
            continue;
        }
        auto& row = page->rows.emplace_back();
        row.title = Text(widget.label); row.text = Text(widget.text_value);
        const auto identity = std::to_string(widget.kind) + "\n" + row.title;
        row.key = "widget_" + Identity(identity + "\n" + std::to_string(occurrences[identity]++));
        row.panel = panel.panel_id; row.widget = widget.widget_id; row.kind = widget.kind;
        row.list_version = widget.list_version;
        row.item = crimson::LongText(nullptr, nullptr, nullptr);
        switch (widget.kind) {
        case BSX_LUA_UI_CHECKBOX:
            row.item = crimson::Toggle(nullptr, nullptr, widget.bool_value != 0); break;
        case BSX_LUA_UI_BUTTON:
            row.item = crimson::Button(nullptr, nullptr); break;
        case BSX_LUA_UI_SLIDER: case BSX_LUA_UI_DRAG_FLOAT:
            if (std::isfinite(widget.float_value) && std::isfinite(widget.min_value) &&
                std::isfinite(widget.max_value) && widget.min_value <= widget.max_value)
                row.item = crimson::Slider(nullptr, nullptr, widget.float_value, widget.min_value, widget.max_value);
            else row.text = "Unavailable numeric value";
            break;
        case BSX_LUA_UI_COMBO: case BSX_LUA_UI_LISTBOX: {
            if (widget.kind == BSX_LUA_UI_COMBO) ParseOptions(row, widget.items_nul, sizeof(widget.items_nul));
            else if (service.copy_list_items) {
                std::size_t bytes{}; std::uint32_t version{};
                service.copy_list_items(service.context, panel.panel_id, widget.widget_id, &version, nullptr, 0, &bytes);
                if (bytes > 0 && bytes <= BSX_LUA_UI_V5_MAX_LIST_BYTES) {
                    std::vector<char> buffer(bytes);
                    if (service.copy_list_items(service.context, panel.panel_id, widget.widget_id, &version,
                                                buffer.data(), buffer.size(), &bytes) &&
                        version == widget.list_version && bytes <= buffer.size()) {
                        ParseOptions(row, buffer.data(), bytes);
                        revision = Hash(buffer.data(), bytes, revision);
                    }
                }
            }
            if (row.labels.size() > BSX_LUA_UI_V5_MAX_LIST_ITEMS) {
                row.labels.clear(); row.text = "List exceeds the BSX service limit";
            } else if (!row.labels.empty() && (widget.kind != BSX_LUA_UI_LISTBOX || row.labels.size() == widget.list_count)) {
                // BSX C 接口的下拉与列表使用 0 基索引，未选中时为 -1；无有效选项时插入前置占位项避免显示原始 -1。
                // BSX C combo and listbox widgets use 0-based indices with -1 when unselected; prepend a sentinel when unselected instead of showing raw -1.
                std::int32_t selected = widget.int_value;
                const auto count = static_cast<std::int32_t>(row.labels.size());
                if (selected < 0 || selected >= count) {
                    static_assert(BSX_LUA_UI_V5_MAX_LIST_ITEMS < CRIMSON_DROPDOWN_MAX_OPTIONS);
                    row.labels.insert(row.labels.begin(), "None");
                    row.option_offset = 1;
                    selected = 0;
                }
                row.item = crimson::Item(CRIMSON_CONTROL_DROPDOWN, nullptr, nullptr, crimson::Value(selected));
            } else {
                // 不完整的列表只提供提示，不能把选项附在只读文本上。
                // A partial list is a message only. Never attach a large option array to a text row.
                row.labels.clear();
                row.text = "Options are unavailable; waiting for a complete snapshot";
            }
            break;
        }
        case BSX_LUA_UI_INPUT_TEXT: case BSX_LUA_UI_HOTKEY:
            row.item = crimson::Text(nullptr, nullptr, nullptr, widget.kind == BSX_LUA_UI_HOTKEY ? 63 : 127);
            row.radial_hide = true;
            break;
        case BSX_LUA_UI_MULTILINE:
            row.item = crimson::MultilineText(nullptr, nullptr, nullptr, 127); break;
        case BSX_LUA_UI_COLOR_PICKER: {
            const auto component = [](float v) { return static_cast<std::uint8_t>(std::lround(std::clamp(std::isfinite(v) ? v : 0.f, 0.f, 1.f) * 255)); };
            row.item = crimson::Color(nullptr, nullptr, {component(widget.color[0]), component(widget.color[1]), component(widget.color[2]), component(widget.color[3])});
            break;
        }
        case BSX_LUA_UI_PROGRESS:
            row.item = crimson::Item(CRIMSON_CONTROL_PROGRESS_BAR, nullptr, nullptr, crimson::Value(widget.float_value));
            row.item.constraints.min_value = 0; row.item.constraints.max_value = 1; row.item.read_only = 1; break;
        case BSX_LUA_UI_TEXT: case BSX_LUA_UI_COLORED_TEXT: case BSX_LUA_UI_SECTION:
        case BSX_LUA_UI_TAB_ITEM: case BSX_LUA_UI_TREE_NODE: case BSX_LUA_UI_TABLE_CELL:
            if (row.text.empty()) row.text = row.title;
            break;
        default: row.text = "This BSX widget is not supported by the menu adapter"; break;
        }
        // 文本、热键、多行输入和只读状态不进入轮盘，避免误触或把长文本塞入扇区。
        // Text, hotkeys, multiline input and read-only status stay out of the wheel to prevent accidental edits and overflow.
        if (row.item.control_type == CRIMSON_CONTROL_LONG_TEXT || row.item.read_only) row.radial_hide = true;
    }
    return page;
}
std::unique_ptr<Page> ConvertSettings(const std::string& folder,
    const bsx_lua_settings_service_v1& service, std::uint64_t& revision) {
    auto page = std::make_unique<Page>(); page->key = "settings"; page->title = "Settings";
    std::vector<bsx_lua_setting_entry_v1> entries(BSX_LUA_SETTINGS_MAX_ENTRIES);
    const auto total = service.list_entries(service.context, folder.c_str(), entries.data(), static_cast<std::uint32_t>(entries.size()));
    for (std::uint32_t i = 0; i < std::min(total, static_cast<std::uint32_t>(entries.size())); ++i) {
        const auto& entry = entries[i];
        auto& row = page->rows.emplace_back(); row.ini = true;
        row.section = Text(entry.section); row.ini_key = Text(entry.key); row.text = Text(entry.value);
        row.key = "ini_" + Identity(row.section + "\n" + row.ini_key);
        row.title = row.section.empty() ? row.ini_key : row.section + " & " + row.ini_key;
        row.description = "Writes settings.ini. Running scripts apply changes when BSX reloads them.";
        row.item = crimson::Text(nullptr, nullptr, nullptr, 191);
        // 满长度字段可能已截断，保持只读，避免把错误身份或部分值写回文件。
        // Full-length fields may be truncated; keep them read-only to avoid writing ambiguous identities or partial values.
        row.item.read_only = row.section.size() >= 63 || row.ini_key.size() >= 63 || row.text.size() >= 191;
        revision = Hash(&entry, sizeof(entry), revision);
    }
    if (total > entries.size()) {
        auto& row = page->rows.emplace_back(); row.key = "limit"; row.title = "Additional settings";
        row.text = "Only the first 64 entries are shown. Other entries are preserved.";
        row.item = crimson::LongText(nullptr, nullptr, nullptr);
    }
    return page;
}
}
