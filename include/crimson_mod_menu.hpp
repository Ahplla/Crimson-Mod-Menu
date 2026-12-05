#pragma once
#include "crimson_mod_menu_api.h"
// 兼容旧导出声明；当前 C++ 操作全部使用连接的统一函数表。
// Preserve legacy declarations; current C++ operations all use the connected unified table.
#include "crimson_mod_menu_enable_api.h"
// v1 的纯数据构造与绑定辅助函数，不依赖宿主导出解析。
// Pure v1 data builders and binding helpers, independent of host export resolution.
#include <windows.h>
#include <xinput.h>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <string>
#include <string_view>
#include <limits>

namespace crimson {

// 构造字符串值
// Build a string setting value
inline CrimsonSettingValue Value(const char* text) { CrimsonSettingValue v{}; v.type = CRIMSON_VALUE_STRING; v.str_val = text; return v; }
// 构造整数值
// Build an int setting value
inline CrimsonSettingValue Value(int n) { CrimsonSettingValue v{}; v.type = CRIMSON_VALUE_INT; v.int_val = n; return v; }
// 构造浮点值
// Build a float setting value
inline CrimsonSettingValue Value(float n) { CrimsonSettingValue v{}; v.type = CRIMSON_VALUE_FLOAT; v.float_val = n; return v; }
// 构造布尔值（内部存为 0/1）
// Build a bool setting value (stored internally as 0/1)
inline CrimsonSettingValue Value(bool b) { CrimsonSettingValue v{}; v.type = CRIMSON_VALUE_BOOL; v.bool_val = b ? 1 : 0; return v; }
// 构造 RGBA 颜色值
// Build an RGBA color setting value
inline CrimsonSettingValue Value(CrimsonColorRGBA c) { CrimsonSettingValue v{}; v.type = CRIMSON_VALUE_COLOR; v.color_val = c; return v; }

// 构造通用设置项；给定值同时作为默认值与当前值
// Build a generic setting item; the given value becomes both default and current value
inline CrimsonModSettingItem Item(CrimsonControlType kind, const char* key, const char* title, CrimsonSettingValue value = {}) {
    CrimsonModSettingItem i{};
    i.key = key;
    i.title = title;
    i.control_type = kind;
    i.current_value = value;
    i.default_value = value;
    return i;
}

// 标记设置项在保存更改后需要重启游戏；实际延迟应用由模组负责。
// Mark an item as requiring a game restart after saving changes; the mod owns deferred application.
inline CrimsonModSettingItem RequiresRestart(CrimsonModSettingItem item, bool required = true) {
    item.requires_restart = required ? 1 : 0;
    return item;
}

// 构造布尔开关项
// Build a toggle (bool switch) item
inline CrimsonModSettingItem Toggle(const char* key, const char* title, bool def_val, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_TOGGLE, key, title, Value(def_val));
    i.description = desc;
    return i;
}

// 构造浮点滑条项（含范围、步进与显示格式）
// Build a float slider item with range, step and display format
inline CrimsonModSettingItem Slider(const char* key, const char* title, float def_val, float min_v, float max_v, float step = 0.05f, const char* fmt = "%.2f", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_SLIDER, key, title, Value(def_val));
    i.description = desc;
    i.constraints.min_value = min_v;
    i.constraints.max_value = max_v;
    i.constraints.step = step;
    i.constraints.value_format = fmt;
    return i;
}

// 构造整数滑条项（内部以浮点约束存储并标记 is_integer）
// Build an integer slider item (stored as float constraints with is_integer flag)
inline CrimsonModSettingItem IntSlider(const char* key, const char* title, int def_val, int min_v, int max_v, int step = 1, const char* fmt = "%d", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_SLIDER, key, title, Value(def_val));
    i.description = desc;
    i.constraints.min_value = static_cast<float>(min_v);
    i.constraints.max_value = static_cast<float>(max_v);
    i.constraints.step = static_cast<float>(step);
    i.constraints.is_integer = 1;
    i.constraints.value_format = fmt;
    return i;
}

// 构造数字输入项（可选整数模式，未给格式时按是否整数选择 "%d"/"%.2f"）
// Build a number input item (optional integer mode; format defaults to "%d" or "%.2f")
inline CrimsonModSettingItem Number(const char* key, const char* title, float def_val, float min_v, float max_v, float step = 1.0f, bool is_int = false, const char* fmt = nullptr, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_NUMBER, key, title, is_int ? Value(static_cast<int>(def_val)) : Value(def_val));
    i.description = desc;
    i.constraints.min_value = min_v;
    i.constraints.max_value = max_v;
    i.constraints.step = step;
    i.constraints.is_integer = is_int ? 1 : 0;
    i.constraints.value_format = fmt ? fmt : (is_int ? "%d" : "%.2f");
    return i;
}

template <size_t N>
// 构造下拉枚举项（选项数量由模板参数 N 在编译期确定）
// Build a dropdown item (option count deduced from template parameter N at compile time)
inline CrimsonModSettingItem Dropdown(const char* key, const char* title, int def_idx, const char* const (&opts)[N], const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_DROPDOWN, key, title, Value(def_idx));
    i.description = desc;
    i.constraints.options = opts;
    i.constraints.option_count = static_cast<uint32_t>(N);
    return i;
}

template <size_t N>
// 构造“枚举 + 动作按钮”项
// Build an enum-plus-action-button item
inline CrimsonModSettingItem EnumButton(const char* key, const char* title, int def_idx, const char* const (&opts)[N], const char* btn_text = "Apply", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_ENUM_BUTTON, key, title, Value(def_idx));
    i.description = desc;
    i.constraints.options = opts;
    i.constraints.option_count = static_cast<uint32_t>(N);
    i.constraints.button_text = btn_text;
    return i;
}

// 构造动作按钮项
// Build an action button item
inline CrimsonModSettingItem Button(const char* key, const char* title, const char* btn_text = "Run", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_BUTTON, key, title);
    i.description = desc;
    i.constraints.button_text = btn_text;
    return i;
}

// 构造单行文本输入项
// Build a single-line text input item
inline CrimsonModSettingItem Text(const char* key, const char* title, const char* def_val = "", uint32_t max_len = 64, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_TEXT, key, title, Value(def_val));
    i.description = desc;
    i.constraints.max_length = max_len;
    return i;
}

// 构造多行文本输入项
// Build a multi-line text input item
inline CrimsonModSettingItem MultilineText(const char* key, const char* title, const char* def_val = "", uint32_t max_len = 512, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_MULTILINE_TEXT, key, title, Value(def_val));
    i.description = desc;
    i.constraints.max_length = max_len;
    return i;
}

// 构造日期项（YYYY-MM-DD，长度上限固定为 10）
// Build a date item (YYYY-MM-DD, max length fixed to 10)
inline CrimsonModSettingItem Date(const char* key, const char* title, const char* def_yyyy_mm_dd = "2026-01-01", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_DATE, key, title, Value(def_yyyy_mm_dd));
    i.description = desc;
    i.constraints.max_length = 10;
    return i;
}

// 构造时间项（HH:MM:SS，长度上限固定为 8）
// Build a time item (HH:MM:SS, max length fixed to 8)
inline CrimsonModSettingItem Time(const char* key, const char* title, const char* def_hh_mm_ss = "12:00:00", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_TIME, key, title, Value(def_hh_mm_ss));
    i.description = desc;
    i.constraints.max_length = 8;
    return i;
}

// 构造键盘按键绑定项
// Build a keyboard keybind item
inline CrimsonModSettingItem Keybind(const char* key, const char* title, const char* def_val = "", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_KEYBIND, key, title, Value(def_val));
    i.description = desc;
    return i;
}

// 构造手柄按键绑定项
// Build a gamepad button bind item
inline CrimsonModSettingItem GamepadBind(const char* key, const char* title, const char* def_val = "", const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_GAMEPAD_BIND, key, title, Value(def_val));
    i.description = desc;
    return i;
}

// 构造 RGBA 颜色选择项
// Build an RGBA color picker item
inline CrimsonModSettingItem Color(const char* key, const char* title, CrimsonColorRGBA def_val, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_COLOR, key, title, Value(def_val));
    i.description = desc;
    return i;
}

// 构造 RGB 颜色选择项
// Build an RGB color picker item
inline CrimsonModSettingItem ColorRgb(const char* key, const char* title, std::uint8_t red,
                                      std::uint8_t green, std::uint8_t blue, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_COLOR_RGB, key, title, Value(CrimsonColorRGBA{red, green, blue, 255}));
    i.description = desc;
    return i;
}

// 构造只读长文本说明块（正文放在 description，read_only 置 1）
// Build a read-only long-text block (body goes to description, read_only set to 1)
inline CrimsonModSettingItem LongText(const char* key, const char* title, const char* body) {
    auto i = Item(CRIMSON_CONTROL_LONG_TEXT, key, title);
    i.description = body;
    i.read_only = 1;
    return i;
}

// 构造自绘行，默认纯展示；交互行需显式启用 focusable，初始高度之后可实时修改。
// Build a display-only custom row by default; interactive rows explicitly enable focusable and may update their height later.
inline CrimsonModSettingItem CustomRow(const char* key, const char* title, float height = 64.0f, const char* desc = nullptr, bool focusable = false) {
    auto i = Item(CRIMSON_CONTROL_CUSTOM_ROW, key, title);
    i.description = desc;
    i.constraints.custom_height = height;
    i.read_only = focusable ? 0 : 1;
    return i;
}

// 构造空设置行 / 空动作行（右侧无控件，类似空白按钮；整行可点击激活或作为排版项）
// Build an empty setting / action row (no right-side control, acts like a blank action button)
inline CrimsonModSettingItem EmptyRow(const char* key, const char* title, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_EMPTY_ROW, key, title);
    i.description = desc;
    return i;
}

// 构造原生排序项控件（原生支持上下移动调整次序与开关启用）
// Build a native reorder item control (native support for moving up/down and toggling enabled state)
inline CrimsonModSettingItem ReorderItem(const char* key, const char* title, bool enabled, int32_t order_idx, int32_t order_tot, const char* desc = nullptr) {
    auto i = Item(CRIMSON_CONTROL_REORDER_ITEM, key, title, Value(enabled));
    i.description = desc;
    i.constraints.order_index = order_idx;
    i.constraints.order_total = order_tot;
    return i;
}

// 按键绑定描述：手柄使用按钮位掩码，键鼠使用 VK；修饰位 1=Ctrl、2=Alt、4=Shift。
// Binding descriptor: gamepad uses button bits, keyboard and mouse use VK; modifier bits are 1=Ctrl, 2=Alt, 4=Shift.
struct Binding { bool gamepad = false; unsigned code = 0, modifiers = 0; };

namespace binding_detail {

struct NamedCode { std::string_view name; unsigned code; };

// 配置名称与 CrimsonRoute 对齐；额外覆盖鼠标、左右修饰键和标点键。
// Config names match CrimsonRoute, with additional mouse, sided modifier and punctuation keys.
inline constexpr NamedCode kKeys[] = {
    {"MouseLeft", VK_LBUTTON}, {"MouseRight", VK_RBUTTON}, {"Cancel", VK_CANCEL},
    {"MouseMiddle", VK_MBUTTON}, {"MouseX1", VK_XBUTTON1}, {"MouseX2", VK_XBUTTON2},
    {"Backspace", VK_BACK}, {"Tab", VK_TAB}, {"Clear", VK_CLEAR}, {"Enter", VK_RETURN},
    {"Shift", VK_SHIFT}, {"Ctrl", VK_CONTROL}, {"Alt", VK_MENU}, {"Pause", VK_PAUSE},
    {"CapsLock", VK_CAPITAL}, {"Escape", VK_ESCAPE}, {"Space", VK_SPACE},
    {"PageUp", VK_PRIOR}, {"PageDown", VK_NEXT}, {"End", VK_END}, {"Home", VK_HOME},
    {"Left", VK_LEFT}, {"Up", VK_UP}, {"Right", VK_RIGHT}, {"Down", VK_DOWN},
    {"Select", VK_SELECT}, {"Print", VK_PRINT}, {"Execute", VK_EXECUTE},
    {"PrintScreen", VK_SNAPSHOT}, {"Insert", VK_INSERT}, {"Delete", VK_DELETE}, {"Help", VK_HELP},
    {"LeftWin", VK_LWIN}, {"RightWin", VK_RWIN}, {"Apps", VK_APPS}, {"Sleep", VK_SLEEP},
    {"NumpadMultiply", VK_MULTIPLY}, {"NumpadAdd", VK_ADD}, {"NumpadSeparator", VK_SEPARATOR},
    {"NumpadSubtract", VK_SUBTRACT}, {"NumpadDecimal", VK_DECIMAL}, {"NumpadDivide", VK_DIVIDE},
    {"NumLock", VK_NUMLOCK}, {"ScrollLock", VK_SCROLL},
    {"LeftShift", VK_LSHIFT}, {"RightShift", VK_RSHIFT}, {"LeftCtrl", VK_LCONTROL},
    {"RightCtrl", VK_RCONTROL}, {"LeftAlt", VK_LMENU}, {"RightAlt", VK_RMENU},
    {"BrowserBack", VK_BROWSER_BACK}, {"BrowserForward", VK_BROWSER_FORWARD},
    {"BrowserRefresh", VK_BROWSER_REFRESH}, {"BrowserStop", VK_BROWSER_STOP},
    {"BrowserSearch", VK_BROWSER_SEARCH}, {"BrowserFavorites", VK_BROWSER_FAVORITES},
    {"BrowserHome", VK_BROWSER_HOME}, {"VolumeMute", VK_VOLUME_MUTE},
    {"VolumeDown", VK_VOLUME_DOWN}, {"VolumeUp", VK_VOLUME_UP},
    {"MediaNext", VK_MEDIA_NEXT_TRACK}, {"MediaPrevious", VK_MEDIA_PREV_TRACK},
    {"MediaStop", VK_MEDIA_STOP}, {"MediaPlayPause", VK_MEDIA_PLAY_PAUSE},
    {"Semicolon", VK_OEM_1}, {"Plus", VK_OEM_PLUS}, {"Comma", VK_OEM_COMMA},
    {"Minus", VK_OEM_MINUS}, {"Period", VK_OEM_PERIOD}, {"Slash", VK_OEM_2},
    {"Backtick", VK_OEM_3}, {"LeftBracket", VK_OEM_4}, {"Backslash", VK_OEM_5},
    {"RightBracket", VK_OEM_6}, {"Quote", VK_OEM_7}, {"Oem8", VK_OEM_8}, {"Oem102", VK_OEM_102},
};

// 手柄名称及输出次序与 CrimsonRoute 一致，另加本项目支持的左右扳机。
// Gamepad names and output order match CrimsonRoute, extended with this project's trigger support.
inline constexpr NamedCode kButtons[] = {
    {"DPadUp", XINPUT_GAMEPAD_DPAD_UP}, {"DPadDown", XINPUT_GAMEPAD_DPAD_DOWN},
    {"DPadLeft", XINPUT_GAMEPAD_DPAD_LEFT}, {"DPadRight", XINPUT_GAMEPAD_DPAD_RIGHT},
    {"Start", XINPUT_GAMEPAD_START}, {"Back", XINPUT_GAMEPAD_BACK},
    {"LeftStick", XINPUT_GAMEPAD_LEFT_THUMB}, {"RightStick", XINPUT_GAMEPAD_RIGHT_THUMB},
    {"LeftShoulder", XINPUT_GAMEPAD_LEFT_SHOULDER}, {"RightShoulder", XINPUT_GAMEPAD_RIGHT_SHOULDER},
    {"A", XINPUT_GAMEPAD_A}, {"B", XINPUT_GAMEPAD_B},
    {"X", XINPUT_GAMEPAD_X}, {"Y", XINPUT_GAMEPAD_Y},
    {"LeftTrigger", 65536u}, {"RightTrigger", 131072u},
};

inline std::string_view Trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == text.npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

inline bool NameEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) return false;
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; };
    for (std::size_t i = 0; i < a.size(); ++i) if (lower(a[i]) != lower(b[i])) return false;
    return true;
}

inline bool Number(std::string_view text, unsigned& value) {
    if (text.empty()) return false;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

inline unsigned KeyCode(std::string_view name) {
    if (name.size() == 1) {
        char c = name.front();
        if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) return c;
    }
    unsigned n = 0;
    if (NameEquals(name.substr(0, 1), "F") && Number(name.substr(1), n) && n >= 1 && n <= 24)
        return VK_F1 + n - 1;
    if (NameEquals(name.substr(0, 6), "Numpad") && Number(name.substr(6), n) && n <= 9)
        return VK_NUMPAD0 + n;
    for (const auto& key : kKeys) if (NameEquals(name, key.name)) return key.code;
    if (NameEquals(name, "Control")) return VK_CONTROL;
    if (NameEquals(name, "Esc")) return VK_ESCAPE;
    // 无通用名称的扩展虚拟键保留明确的 VK_ 名称，确保录制结果可往返。
    // Unnamed extended virtual keys use explicit VK_ names so captured bindings round-trip.
    if (NameEquals(name.substr(0, 3), "VK_") && Number(name.substr(3), n) && n >= 1 && n <= 254) return n;
    return 0;
}

inline std::string KeyName(unsigned code) {
    if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) return std::string(1, static_cast<char>(code));
    if (code >= VK_F1 && code <= VK_F24) return "F" + std::to_string(code - VK_F1 + 1);
    if (code >= VK_NUMPAD0 && code <= VK_NUMPAD9) return "Numpad" + std::to_string(code - VK_NUMPAD0);
    for (const auto& key : kKeys) if (code == key.code) return std::string(key.name);
    return "VK_" + std::to_string(code);
}

// 绑定名称内部工具命名空间结束。
// End of the internal binding-name helpers.
}

// 解析可读绑定：键盘用 Ctrl+A，手柄用 A,B；调用方必须按字段类型区分同名按键。
// Parse readable bindings: Ctrl+A for keyboard, A,B for gamepad; callers select the device from the field type.
inline bool ParseBinding(std::string_view text, Binding& out, bool gamepad = false) {
    using namespace binding_detail;
    out = {};
    text = Trim(text);
    if (text.empty()) return false;
    Binding parsed{gamepad};
    while (true) {
        const auto separator = text.find(gamepad ? ',' : '+');
        const auto token = Trim(text.substr(0, separator));
        if (token.empty()) return false;
        if (gamepad) {
            unsigned code = 0;
            for (const auto& button : kButtons) if (NameEquals(token, button.name)) { code = button.code; break; }
            if (!code || (parsed.code & code)) return false;
            parsed.code |= code;
        } else if (separator != text.npos) {
            const unsigned key = KeyCode(token);
            const unsigned modifier = key == VK_CONTROL ? 1u : key == VK_MENU ? 2u : key == VK_SHIFT ? 4u : 0u;
            if (!modifier || (parsed.modifiers & modifier)) return false;
            parsed.modifiers |= modifier;
        } else {
            parsed.code = KeyCode(token);
            if (!parsed.code) return false;
        }
        if (separator == text.npos) break;
        text.remove_prefix(separator + 1);
    }
    out = parsed;
    return true;
}

// 保存统一的可读名称：键盘修饰键以加号连接，手柄按钮以逗号连接，空串表示解绑。
// Save canonical readable names: plus-separated keyboard modifiers, comma-separated gamepad buttons, empty for unbound.
inline std::string SerializeBinding(const Binding& b) {
    if (!b.code) return {};
    std::string text;
    if (b.gamepad) {
        if (b.code & ~0x3f3ffu) return {};
        for (const auto& button : binding_detail::kButtons) {
            if (!(b.code & button.code)) continue;
            if (!text.empty()) text += ',';
            text += button.name;
        }
    } else {
        if (b.code > 254 || b.modifiers > 7) return {};
        if (b.modifiers & 1) text += "Ctrl+";
        if (b.modifiers & 2) text += "Alt+";
        if (b.modifiers & 4) text += "Shift+";
        text += binding_detail::KeyName(b.code);
    }
    return text;
}

// 汇总手柄输入位：保留 wButtons 的 0xf3ff 位，左右扳机超过阈值时分别置位 65536(bit16)/131072(bit17)
// Gather gamepad input bits: keep the 0xf3ff bits of wButtons; left/right trigger past threshold set 65536 (bit16) or 131072 (bit17)
inline unsigned PadButtons(const XINPUT_GAMEPAD& p) {
    return (p.wButtons & 0xf3ffu) | (p.bLeftTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? 65536u : 0u) | (p.bRightTrigger > XINPUT_GAMEPAD_TRIGGER_THRESHOLD ? 131072u : 0u);
}

// 判断绑定是否命中当前输入状态
// Check whether the binding matches the current input state
inline bool Matches(const Binding& b, unsigned modifiers, unsigned vk, bool keyDown, unsigned padButtons) {
    // code 为 0 表示未绑定，永不匹配
    // code == 0 means unbound, never matches
    if (!b.code) return false;
    // 手柄按位与命中；键盘要求按键按下且 VK 与修饰键完全一致
    // Gamepad matches by bitwise AND; keyboard requires key down plus exact VK and modifiers
    return b.gamepad ? (padButtons & b.code) == b.code : keyDown && vk == b.code && modifiers == b.modifiers;
}

// 序列化与解析范围双滑块值（"low,high" 格式）
// Serialize and parse dual-thumb range slider values ("low,high" format)
inline std::string FormatRangeValue(float low, float high, bool is_integer = false) {
    if (!std::isfinite(low) || !std::isfinite(high)) return {};
    char buffer[128];
    auto format = [&](char* begin, float value) {
        if (!is_integer) return std::to_chars(begin, buffer + sizeof(buffer), value,
            std::chars_format::general, std::numeric_limits<float>::max_digits10);
        const double rounded = std::round(static_cast<double>(value));
        if (rounded < (std::numeric_limits<int32_t>::min)() || rounded > (std::numeric_limits<int32_t>::max)())
            return std::to_chars_result{begin, std::errc::result_out_of_range};
        return std::to_chars(begin, buffer + sizeof(buffer), static_cast<int32_t>(rounded));
    };
    auto first = format(buffer, low);
    if (first.ec != std::errc{} || first.ptr == buffer + sizeof(buffer)) return {};
    *first.ptr++ = ',';
    const auto second = format(first.ptr, high);
    return second.ec == std::errc{} ? std::string(buffer, second.ptr) : std::string{};
}

// 解析范围双滑块值（支持 "low,high" 或 "low~high"）
// Parse a range slider string (supports "low,high" or "low~high")
inline bool ParseRangeValue(std::string_view text, float& out_low, float& out_high) {
    const std::size_t sep = text.find_first_of(",~");
    if (sep == std::string_view::npos) return false;
    // 使用固定小数点并要求完整消费字段，失败时保留调用方输出。
    // Use a fixed decimal point and consume each complete field, preserving caller outputs on failure.
    const auto parse = [](std::string_view field, float& value) {
        const auto start = field.find_first_not_of(" \t\r\n\f\v");
        if (start == std::string_view::npos) return false;
        field = field.substr(start, field.find_last_not_of(" \t\r\n\f\v") - start + 1);
        if (field.front() == '+') {
            field.remove_prefix(1);
            if (!field.empty() && (field.front() == '-' || field.front() == '+')) return false;
        }
        if (field.empty()) return false;
        const auto result = std::from_chars(field.data(), field.data() + field.size(), value);
        return result.ec == std::errc{} && result.ptr == field.data() + field.size() && std::isfinite(value);
    };
    float a = 0, b = 0;
    if (!parse(text.substr(0, sep), a) || !parse(text.substr(sep + 1), b)) return false;
    out_low = (a <= b) ? a : b;
    out_high = (a <= b) ? b : a;
    return true;
}

// crimson 辅助函数命名空间结束。
// End of the crimson helper namespace.
}

// v1 客户端一次协商后复用函数表；模组对象绑定 ID，减少重复参数。
// The v1 client negotiates once and reuses its table; mod objects bind IDs to reduce repeated arguments.
#include <windows.h>
#include <string>
#include <utility>
#include <cstring>

// 保留调用方的 Win32 宏；类定义不随 ANSI、Unicode 或精简头文件选项变化。
// Preserve caller Win32 macros and keep the class definition identical across ANSI, Unicode and lean-header options.
#pragma push_macro("DrawText")
#pragma push_macro("PlaySound")
#undef DrawText
#undef PlaySound

namespace crimson::v1 {
namespace detail {
inline HMODULE HostModule() {    const auto host = GetModuleHandleW(L"CrimsonModMenu.asi");
    return host ? host : GetModuleHandleW(nullptr);
}
}

// 只接受版本 1 的完整成员前缀；失败清零且可重试。
// Accept only complete member prefixes of version 1; failures clear output and permit retry.
inline bool LoadApi(CrimsonModMenuApiV1& out, HMODULE host = detail::HostModule()) {
    out = {};
    if (!host) return false;
    const auto query = reinterpret_cast<CrimsonModMenuGetApiFn>(GetProcAddress(host, "CrimsonModMenu_GetApi"));
    if (!query) return false;
    CrimsonModMenuApiV1 api{};
    if (!query(CRIMSON_MOD_MENU_API_VERSION_1, &api, sizeof(api)) ||
        api.api_version != CRIMSON_MOD_MENU_API_VERSION_1 || api.struct_size < CRIMSON_MOD_MENU_API_V1_BASE_SIZE ||
        api.struct_size > sizeof(api) || (api.struct_size-CRIMSON_MOD_MENU_API_V1_BASE_SIZE)%sizeof(void*) != 0) return false;
    if (!(api.register_mod &&
        api.unregister_mod &&
        api.set_binding_filter &&
        api.update_item &&
        api.create_text_editor &&
        api.destroy_text_editor &&
        api.default_text_editor_style &&
        api.draw_text_editor &&
        api.get_text_editor_text &&
        api.set_text_editor_text &&
        api.focus_text_editor &&
        api.update_tab_content &&
        api.set_section_visible &&
        api.open_custom_page &&
        api.close_custom_page &&
        api.get_visible_items &&
        api.is_menu_open &&
        api.draw_text_utf8 &&
        api.draw_text_wide &&
        api.refresh &&
        api.set_item_callbacks &&
        api.set_overlay_layer &&
        api.show_dialog &&
        api.close_dialog)) return false;
    // 旧宿主只返回已知前缀；尾部保持清零，声明存在的成员必须非空。
    // Older hosts return a known prefix; keep its tail zero and require every advertised member to be nonnull.
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_tab_actions) + sizeof(api.set_tab_actions) && !api.set_tab_actions) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_tab_managed) + sizeof(api.set_tab_managed) && !api.set_tab_managed) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_item_presentation) + sizeof(api.set_item_presentation) && !api.set_item_presentation) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_item_icon) + sizeof(api.set_item_icon) && !api.set_item_icon) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_table_cell_styles) + sizeof(api.set_table_cell_styles) && !api.set_table_cell_styles) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,copy_active_language) + sizeof(api.copy_active_language) && !api.copy_active_language) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,overlay_state) + sizeof(api.overlay_state) && !api.overlay_state) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,copy_game_font) + sizeof(api.copy_game_font) && !api.copy_game_font) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,game_font_revision) + sizeof(api.game_font_revision) && !api.game_font_revision) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,enable_host_persistence) + sizeof(api.enable_host_persistence) && !api.enable_host_persistence) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,get_stored_value) + sizeof(api.get_stored_value) && !api.get_stored_value) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_item_chart) + sizeof(api.set_item_chart) && !api.set_item_chart) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,push_chart_sample) + sizeof(api.push_chart_sample) && !api.push_chart_sample) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,show_toast) + sizeof(api.show_toast) && !api.show_toast) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,cancel_toast) + sizeof(api.cancel_toast) && !api.cancel_toast) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_hotkey_listener) + sizeof(api.set_hotkey_listener) && !api.set_hotkey_listener) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_hotkey_enabled) + sizeof(api.set_hotkey_enabled) && !api.set_hotkey_enabled) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,audio_is_available) + sizeof(api.audio_is_available) && !api.audio_is_available) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,play_ui_sound) + sizeof(api.play_ui_sound) && !api.play_ui_sound) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,play_ui_event) + sizeof(api.play_ui_event) && !api.play_ui_event) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,ui_sound_event_name) + sizeof(api.ui_sound_event_name) && !api.ui_sound_event_name) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,update_toast) + sizeof(api.update_toast) && !api.update_toast) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,dismiss_toast) + sizeof(api.dismiss_toast) && !api.dismiss_toast) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_item_tooltip) + sizeof(api.set_item_tooltip) && !api.set_item_tooltip) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,show_knowledge_popup) + sizeof(api.show_knowledge_popup) && !api.show_knowledge_popup) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_item_radial) + sizeof(api.set_item_radial) && !api.set_item_radial) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,show_input_dialog) + sizeof(api.show_input_dialog) && !api.show_input_dialog) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,show_multiline_input_dialog) + sizeof(api.show_multiline_input_dialog) && !api.show_multiline_input_dialog) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,open_custom_page_ex) + sizeof(api.open_custom_page_ex) && !api.open_custom_page_ex) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,is_mod_enabled) + sizeof(api.is_mod_enabled) && !api.is_mod_enabled) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_enabled_listener) + sizeof(api.set_enabled_listener) && !api.set_enabled_listener) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_discard_callback) + sizeof(api.set_discard_callback) && !api.set_discard_callback) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_item_radial_options) + sizeof(api.set_item_radial_options) && !api.set_item_radial_options) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,set_item_radial_state) + sizeof(api.set_item_radial_state) && !api.set_item_radial_state) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,scroll_tab) + sizeof(api.scroll_tab) && !api.scroll_tab) return false;
    if (api.struct_size >= offsetof(CrimsonModMenuApiV1,get_tab_scroll) + sizeof(api.get_tab_scroll) && !api.get_tab_scroll) return false;
    std::memset(reinterpret_cast<unsigned char*>(&api)+api.struct_size,0,sizeof(api)-api.struct_size);
    out = api;
    return true;
}

// 独立便利调用也通过主表；长期持有的 Client 与 Mod 复用已协商表。
// Standalone convenience calls use the main table; long-lived Client and Mod objects reuse their negotiated table.
inline CrimsonToastHandle ShowToast(const char* mod_id, const CrimsonToast& toast, HMODULE host = detail::HostModule()) {
    CrimsonModMenuApiV1 api{};
    return LoadApi(api,host) && api.show_toast ? api.show_toast(mod_id,&toast) : 0;
}
inline bool CancelToast(const char* mod_id, CrimsonToastHandle handle, HMODULE host = detail::HostModule()) {
    CrimsonModMenuApiV1 api{};
    return LoadApi(api,host) && api.cancel_toast && api.cancel_toast(mod_id,handle);
}
inline bool EnableHostPersistence(const char* mod_id, uint32_t flags = CRIMSON_HOST_PERSISTENCE_DEFAULT,
                                  HMODULE host = detail::HostModule()) {
    CrimsonModMenuApiV1 api{};
    return LoadApi(api,host) && api.enable_host_persistence && api.enable_host_persistence(mod_id,flags);
}

// 读取存储值；字符串复制到 text，value.str_val 指向 text，text 修改或销毁前有效。
// Read a stored value; strings are copied into text and value.str_val points at it until text changes or is destroyed.
inline bool ReadStoredValue(CrimsonModMenuGetStoredValueFn get, const char* mod_id, const char* tab,
                            const char* item, CrimsonSettingValue& value, std::string& text) {
    value = {};
    text.clear();
    if (!get) return false;
    uint32_t required = 0;
    int result = get(mod_id, tab, item, &value, nullptr, 0, &required);
    for (unsigned retry = 0; result == CRIMSON_STORED_VALUE_BUFFER_TOO_SMALL && required && retry < 3; ++retry) {
        text.resize(required);
        result = get(mod_id, tab, item, &value, text.data(), required, &required);
        if (result == CRIMSON_STORED_VALUE_FOUND) {
            // 两次读取之间类型可能改变；仅对带有效长度的字符串缩减缓冲区。
            // The type can change between reads; shrink only strings with a valid returned length.
            if (value.type == CRIMSON_VALUE_STRING && required && required <= text.size()) {
                text.resize(required - 1);
                value.str_val = text.c_str();
            } else if (value.type != CRIMSON_VALUE_STRING) text.clear();
            else result = CRIMSON_STORED_VALUE_MISSING;
        }
    }
    if (result != CRIMSON_STORED_VALUE_FOUND) {
        value = {};
        text.clear();
        return false;
    }
    return true;
}

inline bool GetStoredValue(const char* mod_id, const char* tab, const char* item, CrimsonSettingValue& value,
                           std::string& text, HMODULE host = detail::HostModule()) {
    CrimsonModMenuApiV1 api{};
    LoadApi(api,host);
    return ReadStoredValue(api.get_stored_value,mod_id,tab,item,value,text);
}

// 启停能力来自指定宿主的统一函数表，较短的旧表按不支持处理。
// Enable capability comes from the selected host table; shorter older tables report it unavailable.
inline bool HasEnableSwitch(HMODULE host = detail::HostModule()) {
    CrimsonModMenuApiV1 api{};
    return LoadApi(api, host) && CRIMSON_API_HAS(api, is_mod_enabled) && CRIMSON_API_HAS(api, set_enabled_listener);
}

class Client {
public:
    bool Connect(HMODULE host = detail::HostModule()) { return LoadApi(api_,host); }
    bool HasEnableSwitch() const { return CRIMSON_API_HAS(api_, is_mod_enabled) && CRIMSON_API_HAS(api_, set_enabled_listener); }
    explicit operator bool() const noexcept { return api_.register_mod != nullptr; }
    const CrimsonModMenuApiV1& Api() const noexcept { return api_; }
    bool HasHotkeys() const noexcept { return api_.set_hotkey_listener && api_.set_hotkey_enabled; }
    bool HasAudio() const noexcept { return api_.play_ui_sound != nullptr; }
    bool IsAudioAvailable() const { return api_.audio_is_available && api_.audio_is_available(); }
    bool PlayUiSound(CrimsonUiSound sound, float volume = 1.0f) const {
        return api_.play_ui_sound && api_.play_ui_sound(static_cast<uint32_t>(sound),volume);
    }
    bool PlayUiSound(const char* event_name, float volume = 1.0f) const {
        return api_.play_ui_event && api_.play_ui_event(event_name,volume);
    }
    bool RefreshMods() const { return api_.refresh && api_.refresh(nullptr, nullptr, CRIMSON_REFRESH_MOD_LIST); }
    bool IsMenuOpen() const { return api_.is_menu_open && api_.is_menu_open(); }
    // 坐标参数接受 int 与 float，调用点的整数不再隐式收窄而触发 C4244。
    // The coordinate parameters accept int and float, so integer call sites no longer narrow implicitly and trigger C4244.
    template<class X,class Y,class W,class H>
    bool DrawOverlayText(void* target, const char* text, X x, Y y, W w, H h, const CrimsonDrawTextParams* params = nullptr) const {
        return api_.draw_text_utf8 && api_.draw_text_utf8(target, text, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), params);
    }
    template<class X,class Y,class W,class H>
    bool DrawOverlayText(void* target, const wchar_t* text, X x, Y y, W w, H h, const CrimsonDrawTextParams* params = nullptr) const {
        return api_.draw_text_wide && api_.draw_text_wide(target, text, static_cast<float>(x), static_cast<float>(y), static_cast<float>(w), static_cast<float>(h), params);
    }
    // 兼容旧名称以及 Windows 宏展开后的名称，新代码使用上面的无冲突方法。
    // Support legacy names and their Windows macro expansions; new code uses the collision-free methods above.
    template<class... Args> bool PlaySound(Args&&... args) const { return PlayUiSound(std::forward<Args>(args)...); }
    template<class... Args> bool PlaySoundA(Args&&... args) const { return PlayUiSound(std::forward<Args>(args)...); }
    template<class... Args> bool PlaySoundW(Args&&... args) const { return PlayUiSound(std::forward<Args>(args)...); }
    template<class... Args> bool DrawText(Args&&... args) const { return DrawOverlayText(std::forward<Args>(args)...); }
    template<class... Args> bool DrawTextA(Args&&... args) const { return DrawOverlayText(std::forward<Args>(args)...); }
    template<class... Args> bool DrawTextW(Args&&... args) const { return DrawOverlayText(std::forward<Args>(args)...); }

    // 抽象内存与签名扫描辅助方法
    // Abstract memory and signature scanner helpers
    bool ScanModuleInfo(const char* module_name, CrimsonModuleInfo& out_info) const {
        out_info.struct_size = sizeof(out_info);
        return CRIMSON_API_HAS(api_, scan_module_info) && api_.scan_module_info(module_name, &out_info) != 0;
    }
    bool ScanPattern(const CrimsonScanRequest& request, CrimsonScanResult& out_result) const {
        out_result.struct_size = sizeof(out_result);
        return CRIMSON_API_HAS(api_, scan_pattern) && api_.scan_pattern(&request, &out_result) != 0;
    }
    void* ScanUniqueCode(const char* pattern_ida, const char* module_name = nullptr,
                         int32_t result_offset = 0, uint32_t extra_flags = 0,
                         CrimsonScanResult* out_result = nullptr) const {
        CrimsonScanRequest req{};
        req.struct_size = sizeof(req);
        req.module_name = module_name;
        req.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
        req.pattern_ida = pattern_ida;
        req.result_offset = result_offset;
        req.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | extra_flags;
        CrimsonScanResult local{};
        CrimsonScanResult* res = out_result ? out_result : &local;
        return ScanPattern(req, *res) ? res->match_address : nullptr;
    }
    bool ScanResolve(const CrimsonScanResolveRequest& request, CrimsonScanResolveResult& out_result) const {
        out_result.struct_size = sizeof(out_result);
        return CRIMSON_API_HAS(api_, scan_resolve) && api_.scan_resolve(&request, &out_result) != 0;
    }
    bool ScanRttiVtable(const CrimsonRttiVtableRequest& request, CrimsonRttiVtableResult& out_result) const {
        out_result.struct_size = sizeof(out_result);
        return CRIMSON_API_HAS(api_, scan_rtti_vtable) && api_.scan_rtti_vtable(&request, &out_result) != 0;
    }
    bool GetHookInfo(CrimsonHookHandle handle, CrimsonHookInfo& out_info) const {
        out_info.struct_size = sizeof(out_info);
        return CRIMSON_API_HAS(api_, get_hook_info) && api_.get_hook_info(handle, &out_info) != 0;
    }
    bool ListTargetHooks(void* target, bool is_vtable_slot, CrimsonHookInfo* out_infos,
                         uint32_t max_count, uint32_t* out_total) const {
        return CRIMSON_API_HAS(api_, list_target_hooks) &&
               api_.list_target_hooks(target, is_vtable_slot ? 1 : 0, out_infos, max_count, out_total) != 0;
    }
    bool InspectTargetDetour(const void* target, CrimsonDetourInfo& out_info) const {
        out_info.struct_size = sizeof(out_info);
        return CRIMSON_API_HAS(api_, inspect_target_detour) && api_.inspect_target_detour(target, &out_info) != 0;
    }
    bool ListModHooks(const char* mod_id, CrimsonHookInfo* out_infos,
                      uint32_t max_count, uint32_t* out_total) const {
        return CRIMSON_API_HAS(api_, list_mod_hooks) &&
               api_.list_mod_hooks(mod_id, out_infos, max_count, out_total) != 0;
    }
    bool GetHookDiagnostics(CrimsonHookDiagnostics& out_diag) const {
        out_diag.struct_size = sizeof(out_diag);
        return CRIMSON_API_HAS(api_, get_hook_diagnostics) && api_.get_hook_diagnostics(&out_diag) != 0;
    }
private:
    CrimsonModMenuApiV1 api_{};
};

// Client 必须比 Mod 活得更久；显式注册与注销，析构不调用宿主。
// Client must outlive Mod; registration and removal are explicit and destruction never calls the host.
class Mod {
public:
    Mod(const Client& client, std::string id) : client_(client), id_(std::move(id)) {}
    bool Register(CrimsonModRegistration registration = {}) const {
        registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
        registration.struct_size = sizeof(registration);
        registration.mod_id = id_.c_str();
        return Api().register_mod && Api().register_mod(&registration);
    }
    bool Unregister() const { return Api().unregister_mod && Api().unregister_mod(id_.c_str()); }
    bool Refresh(const char* tab = nullptr, CrimsonRefreshScope scope = CRIMSON_REFRESH_MOD) const {
        if (tab && *tab && scope == CRIMSON_REFRESH_MOD) scope = CRIMSON_REFRESH_TAB;
        return Api().refresh && Api().refresh(id_.c_str(), tab, scope);
    }
    bool SetTabContent(const char* tab, const CrimsonModTabContent* content) const {
        return Api().update_tab_content && Api().update_tab_content(id_.c_str(), tab, content);
    }
    bool UpdateItem(const char* tab, const CrimsonModSettingItem& item, const char* target_key = nullptr) const {
        return Api().update_item && Api().update_item(id_.c_str(), tab, target_key ? target_key : item.key, &item);
    }
    bool SetSectionVisible(const char* tab, const char* section, bool visible) const {
        return Api().set_section_visible && Api().set_section_visible(id_.c_str(), tab, section, visible);
    }
    bool SetBindingFilter(const char* tab, const char* item, const CrimsonBindingFilter* filter) const {
        return Api().set_binding_filter && Api().set_binding_filter(id_.c_str(), tab, item, filter);
    }
    bool SetItemCallbacks(const char* item, const CrimsonItemCallbacks* callbacks) const {
        return Api().set_item_callbacks && Api().set_item_callbacks(id_.c_str(), item, callbacks);
    }
    bool SetTabActions(const char* tab, const CrimsonTabAction* actions, uint32_t count) const {
        return Api().set_tab_actions && Api().set_tab_actions(id_.c_str(),tab,actions,count);
    }
    bool ScrollTab(const char* tab, CrimsonTabScrollMode mode, float offset = 0) const {
        return CRIMSON_API_HAS(Api(), scroll_tab) && Api().scroll_tab(id_.c_str(), tab, mode, offset);
    }
    bool GetTabScroll(const char* tab, CrimsonTabScrollState& state) const {
        state = {sizeof(state)};
        return CRIMSON_API_HAS(Api(), get_tab_scroll) && Api().get_tab_scroll(id_.c_str(), tab, &state);
    }
    bool SetTabManaged(const char* tab, bool managed) const {
        return Api().set_tab_managed && Api().set_tab_managed(id_.c_str(),tab,managed);
    }
    bool SetItemPresentation(const char* tab, const char* item, uint32_t flags) const {
        return Api().set_item_presentation && Api().set_item_presentation(id_.c_str(),tab,item,flags);
    }
    // 每个控件独立声明显示位置，使用同一 API 表的可选成员；旧宿主返回 false。
    // Each control independently declares placement through an optional member of the same API table; older hosts return false.
    bool SetItemRadial(const char* tab, const char* item, uint32_t flags) const {
        return CRIMSON_API_HAS(Api(), set_item_radial) && Api().set_item_radial(id_.c_str(), tab, item, flags);
    }
    // 配置轮盘显示标志与状态转换模式（如将按钮或热键转换为开关或多状态控件）。
    // Configure radial display flags and state mode (e.g. turning a button or hotkey into a toggle or multi-state control).
    bool SetItemRadialOptions(const char* tab, const char* item, const CrimsonRadialItemOptions* options) const {
        return CRIMSON_API_HAS(Api(), set_item_radial_options) && Api().set_item_radial_options(id_.c_str(), tab, item, options);
    }
    bool SetItemRadialOptions(const char* tab, const char* item, const CrimsonRadialItemOptions& options) const {
        return SetItemRadialOptions(tab, item, &options);
    }
    bool SetItemRadialToggle(const char* tab, const char* item, bool active, uint32_t flags = CRIMSON_RADIAL_DEFAULT,
                             const char* off_label = nullptr, const char* on_label = nullptr) const {
        const char* labels[2]{off_label ? off_label : "", on_label ? on_label : ""};
        const bool has_labels = (off_label && *off_label) || (on_label && *on_label);
        CrimsonRadialItemOptions opts{};
        opts.struct_size = sizeof(opts);
        opts.flags = flags;
        opts.state_mode = CRIMSON_RADIAL_STATE_TOGGLE;
        opts.states = has_labels ? labels : nullptr;
        opts.state_count = has_labels ? 2u : 0u;
        opts.active_state = active ? 1 : 0;
        opts.is_active = -1;
        return SetItemRadialOptions(tab, item, opts);
    }
    bool SetItemRadialMultiState(const char* tab, const char* item, const char* const* states, uint32_t state_count,
                                 int32_t active_state = 0, uint32_t flags = CRIMSON_RADIAL_DEFAULT,
                                 int32_t is_active = -1) const {
        CrimsonRadialItemOptions opts{};
        opts.struct_size = sizeof(opts);
        opts.flags = flags;
        opts.state_mode = CRIMSON_RADIAL_STATE_MULTI;
        opts.states = states;
        opts.state_count = state_count;
        opts.active_state = active_state;
        opts.is_active = is_active;
        return SetItemRadialOptions(tab, item, opts);
    }
    bool SetItemRadialState(const char* tab, const char* item, const CrimsonRadialItemState& state) const {
        return CRIMSON_API_HAS(Api(), set_item_radial_state) && Api().set_item_radial_state(id_.c_str(), tab, item, &state);
    }
    bool SetItemRadialToggleState(const char* tab, const char* item, bool active, const char* status_text = nullptr) const {
        CrimsonRadialItemState state{};
        state.struct_size = sizeof(state);
        state.active_state = active ? 1 : 0;
        state.is_active = -1;
        state.status_text = status_text;
        return SetItemRadialState(tab, item, state);
    }
    bool SetItemRadialMultiStateIndex(const char* tab, const char* item, int32_t active_state, int32_t is_active = -1,
                                      const char* status_text = nullptr) const {
        CrimsonRadialItemState state{};
        state.struct_size = sizeof(state);
        state.active_state = active_state;
        state.is_active = is_active;
        state.status_text = status_text;
        return SetItemRadialState(tab, item, state);
    }
    bool SetItemIcon(const char* tab, const char* item, const CrimsonItemIcon* icon) const {
        return Api().set_item_icon && Api().set_item_icon(id_.c_str(),tab,item,icon);
    }
    // 空指针或空串清除该行的提示，宿主在返回前复制文本。
    // A null pointer or empty string clears the row's tooltip, and the host copies the text before returning.
    bool SetItemTooltip(const char* tab, const char* item, const char* text) const {
        return Api().set_item_tooltip && Api().set_item_tooltip(id_.c_str(),tab,item,text);
    }
    bool SetTableCellStyles(const char* tab, const char* item, const CrimsonTableCellStyle* styles, uint32_t count) const {
        return Api().set_table_cell_styles && Api().set_table_cell_styles(id_.c_str(),tab,item,styles,count);
    }
    bool SetItemChart(const char* tab, const char* item, const CrimsonChart* chart) const {
        return Api().set_item_chart && Api().set_item_chart(id_.c_str(),tab,item,chart);
    }
    bool PushChartSample(const char* tab, const char* item, uint32_t series, float value) const {
        return Api().push_chart_sample && Api().push_chart_sample(id_.c_str(),tab,item,series,value);
    }
    bool SetHotkeyListener(const char* id, const CrimsonHotkeyListener* listener) const {
        const auto set = Api().set_hotkey_listener;
        return set && set(id_.c_str(), id, listener);
    }
    bool ListenHotkeys(const char* id, const char* const* bindings, uint32_t count,
                       CrimsonHotkeyCallbackFn callback, void* user = nullptr) const {
        const CrimsonHotkeyListener listener{sizeof(listener), bindings, count, nullptr, nullptr, callback, user, 0, 1};
        return SetHotkeyListener(id, &listener);
    }
    bool ListenHotkey(const char* id, const char* binding, CrimsonHotkeyCallbackFn callback,
                      void* user = nullptr) const {
        return ListenHotkeys(id, &binding, 1, callback, user);
    }
    bool ListenItemHotkey(const char* id, const char* tab, const char* item, CrimsonHotkeyCallbackFn callback,
                          void* user = nullptr) const {
        const CrimsonHotkeyListener listener{sizeof(listener), nullptr, 0, tab, item, callback, user, 0, 1};
        return SetHotkeyListener(id, &listener);
    }
    bool SetHotkeyEnabled(const char* id, bool enabled) const {
        const auto set = Api().set_hotkey_enabled;
        return set && set(id_.c_str(), id, enabled);
    }
    bool RemoveHotkeyListener(const char* id) const { return SetHotkeyListener(id, nullptr); }
    bool SetOverlay(const char* layer, const CrimsonOverlayLayer* config) const {
        return Api().set_overlay_layer && Api().set_overlay_layer(id_.c_str(), layer, config);
    }
    bool OpenPage(const char* page, const CrimsonModCustomPageCallbacks& callbacks, void* user = nullptr) const {
        return Api().open_custom_page && Api().open_custom_page(id_.c_str(), page, &callbacks, user);
    }
    bool ClosePage() const { return Api().close_custom_page && Api().close_custom_page(id_.c_str()); }
    bool OpenPage(const char* page, const CrimsonCustomPageOptions& options) const {
        return CRIMSON_API_HAS(Api(), open_custom_page_ex) && Api().open_custom_page_ex(id_.c_str(), page, &options);
    }
    CrimsonDialogHandle ShowInputDialog(const CrimsonInputDialogOptions& options) const {
        return CRIMSON_API_HAS(Api(), show_input_dialog) ? Api().show_input_dialog(id_.c_str(), &options) : 0;
    }
    CrimsonDialogHandle ShowMultilineInputDialog(const CrimsonInputDialogOptions& options) const {
        return CRIMSON_API_HAS(Api(), show_multiline_input_dialog) ? Api().show_multiline_input_dialog(id_.c_str(), &options) : 0;
    }
    bool GetVisibleItems(CrimsonVisibleItemInfo* items, uint32_t capacity, uint32_t* total) const {
        return Api().get_visible_items && Api().get_visible_items(id_.c_str(), items, capacity, total);
    }
    CrimsonDialogHandle ShowDialog(const CrimsonDialogOptions& options) const {
        return Api().show_dialog ? Api().show_dialog(id_.c_str(), &options) : 0;
    }
    // 知识弹窗复用弹窗句柄与结果回调，表尾成员缺失时返回零。
    // Knowledge popups reuse dialog handles and result callbacks, returning zero when the tail member is absent.
    CrimsonDialogHandle ShowKnowledgePopup(const CrimsonKnowledgePopup& popup) const {
        return Api().show_knowledge_popup ? Api().show_knowledge_popup(id_.c_str(), &popup) : 0;
    }
    // 启停状态由宿主保存；旧版宿主或缺省返回行为按未禁用处理。
    // The host stores the enable state; older hosts or failures report an enabled mod.
    bool IsEnabled() const { return !CRIMSON_API_HAS(Api(), is_mod_enabled) || Api().is_mod_enabled(id_.c_str()) != 0; }
    bool SetEnabledListener(CrimsonModEnabledChangedFn fn, void* user_data,
                            uint32_t flags = CRIMSON_MOD_ENABLE_DEFAULT) const {
        return CRIMSON_API_HAS(Api(), set_enabled_listener) && Api().set_enabled_listener(id_.c_str(), fn, user_data, flags) != 0;
    }
    bool SetDiscardCallback(CrimsonModDiscardChangesFn callback, void* user_data = nullptr) const {
        return CRIMSON_API_HAS(Api(), set_discard_callback) && Api().set_discard_callback(id_.c_str(), callback, user_data) != 0;
    }
    bool CloseDialog(CrimsonDialogHandle dialog) const {
        return Api().close_dialog && Api().close_dialog(id_.c_str(), dialog);
    }
    CrimsonToastHandle ShowToast(const CrimsonToast& toast) const { return Api().show_toast ? Api().show_toast(id_.c_str(), &toast) : 0; }
    bool CancelToast(CrimsonToastHandle handle) const { return Api().cancel_toast && Api().cancel_toast(id_.c_str(), handle); }
    bool UpdateToast(CrimsonToastHandle handle, const CrimsonToast& toast) const {
        return Api().update_toast && Api().update_toast(id_.c_str(),handle,&toast);
    }
    bool DismissToast(CrimsonToastHandle handle) const {
        return Api().dismiss_toast && Api().dismiss_toast(id_.c_str(),handle);
    }
    bool EnableHostPersistence(uint32_t flags = CRIMSON_HOST_PERSISTENCE_DEFAULT) const {
        return Api().enable_host_persistence && Api().enable_host_persistence(id_.c_str(), flags);
    }
    bool GetStoredValue(const char* tab, const char* item, CrimsonSettingValue& value, std::string& text) const {
        return ReadStoredValue(Api().get_stored_value,id_.c_str(),tab,item,value,text);
    }

    // 托管模组日志辅助方法（默认 5 份轮转、与宿主同格式，无需手动管理文件）
    // Host-managed mod logging helpers (default 5-file rotation in host format, zero manual file handling)
    bool ConfigureLog(uint32_t max_files = 5, CrimsonLogLevel min_level = CRIMSON_LOG_TRACE,
                      uint32_t flags = CRIMSON_MOD_LOG_DEFAULT) const {
        if (!CRIMSON_API_HAS(Api(), configure_mod_log)) return false;
        const CrimsonModLogConfig cfg{sizeof(cfg), max_files, min_level, flags};
        return Api().configure_mod_log(id_.c_str(), &cfg) != 0;
    }
    bool Log(CrimsonLogLevel level, const char* message, const char* category = nullptr) const {
        return CRIMSON_API_HAS(Api(), log_mod_message) &&
               Api().log_mod_message(id_.c_str(), level, category, message) != 0;
    }
    bool LogTrace(const char* message, const char* category = nullptr) const { return Log(CRIMSON_LOG_TRACE, message, category); }
    bool LogDebug(const char* message, const char* category = nullptr) const { return Log(CRIMSON_LOG_DEBUG, message, category); }
    bool LogInfo(const char* message, const char* category = nullptr) const { return Log(CRIMSON_LOG_INFO, message, category); }
    bool LogWarn(const char* message, const char* category = nullptr) const { return Log(CRIMSON_LOG_WARN, message, category); }
    bool LogError(const char* message, const char* category = nullptr) const { return Log(CRIMSON_LOG_ERROR, message, category); }
    bool FlushLog() const {
        return CRIMSON_API_HAS(Api(), flush_mod_log) && Api().flush_mod_log(id_.c_str()) != 0;
    }
    std::string GetLogPath() const {
        if (!CRIMSON_API_HAS(Api(), copy_mod_log_path)) return {};
        const uint32_t required = Api().copy_mod_log_path(id_.c_str(), nullptr, 0);
        if (required <= 1) return {};
        std::string out(required, '\0');
        if (Api().copy_mod_log_path(id_.c_str(), out.data(), required) != required) return {};
        out.pop_back();
        return out;
    }

    // 多模组安全托管 Hook 辅助方法（支持内联、虚表槽、导出函数、RTTI、扫描一体化与批量控制）
    // Multi-mod safe managed Hook helpers (inline, vtable slot, export, RTTI, scan-and-hook, and batch controls)
    CrimsonHookHandle InstallHook(const CrimsonHookRequest& request) const {
        return CRIMSON_API_HAS(Api(), install_hook) ? Api().install_hook(id_.c_str(), &request) : 0;
    }
    CrimsonHookHandle InstallHook(void* target, void* detour, void** original_out,
                                  const char* hook_name = nullptr, int32_t priority = 0,
                                  uint32_t flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD) const {
        CrimsonHookRequest req{};
        req.struct_size = sizeof(req);
        req.hook_name = hook_name;
        req.target = target;
        req.detour = detour;
        req.original_out = original_out;
        req.priority = priority;
        req.flags = flags;
        return InstallHook(req);
    }
    bool InstallHooks(const CrimsonHookRequest* requests, uint32_t count, CrimsonHookHandle* out_handles) const {
        return CRIMSON_API_HAS(Api(), install_hooks) &&
               Api().install_hooks(id_.c_str(), requests, count, out_handles) != 0;
    }
    CrimsonHookHandle InstallExportHook(const char* module_name, const char* proc_name,
                                        void* detour, void** original_out,
                                        const char* hook_name = nullptr, int32_t priority = 0,
                                        uint32_t flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD) const {
        if (!CRIMSON_API_HAS(Api(), install_export_hook)) return 0;
        CrimsonHookRequest req{};
        req.struct_size = sizeof(req);
        req.hook_name = hook_name;
        req.detour = detour;
        req.original_out = original_out;
        req.priority = priority;
        req.flags = flags;
        return Api().install_export_hook(id_.c_str(), module_name, proc_name, &req);
    }
    CrimsonHookHandle InstallRttiVtableHook(const CrimsonRttiVtableRequest& rtti_request,
                                            const CrimsonHookRequest& hook_request,
                                            CrimsonRttiVtableResult* out_rtti = nullptr) const {
        return CRIMSON_API_HAS(Api(), install_rtti_vtable_hook)
            ? Api().install_rtti_vtable_hook(id_.c_str(), &rtti_request, &hook_request, out_rtti) : 0;
    }
    CrimsonHookHandle ScanAndInstallHook(const CrimsonScanRequest& scan_request,
                                         const CrimsonHookRequest& hook_request,
                                         CrimsonScanResult* out_scan = nullptr) const {
        return CRIMSON_API_HAS(Api(), scan_and_install_hook)
            ? Api().scan_and_install_hook(id_.c_str(), &scan_request, &hook_request, out_scan) : 0;
    }
    bool EnableHook(CrimsonHookHandle handle) const {
        return CRIMSON_API_HAS(Api(), enable_hook) && Api().enable_hook(id_.c_str(), handle) != 0;
    }
    bool DisableHook(CrimsonHookHandle handle) const {
        return CRIMSON_API_HAS(Api(), disable_hook) && Api().disable_hook(id_.c_str(), handle) != 0;
    }
    bool SetHooksEnabled(bool enabled, const CrimsonHookHandle* handles = nullptr, uint32_t count = 0) const {
        return CRIMSON_API_HAS(Api(), set_hooks_enabled) &&
               Api().set_hooks_enabled(id_.c_str(), handles, count, enabled ? 1 : 0) != 0;
    }
    bool SetHookPriority(CrimsonHookHandle handle, int32_t new_priority) const {
        return CRIMSON_API_HAS(Api(), set_hook_priority) &&
               Api().set_hook_priority(id_.c_str(), handle, new_priority) != 0;
    }
    bool RemoveHook(CrimsonHookHandle handle) const {
        return CRIMSON_API_HAS(Api(), remove_hook) && Api().remove_hook(id_.c_str(), handle) != 0;
    }
    bool RemoveAllHooks() const {
        return CRIMSON_API_HAS(Api(), remove_mod_hooks) && Api().remove_mod_hooks(id_.c_str()) != 0;
    }
private:
    const CrimsonModMenuApiV1& Api() const { return client_.Api(); }
    const Client& client_;
    std::string id_;
};

// 编辑器保存创建时的函数表，移动后所有权唯一；宿主卸载前销毁所有编辑器。
// Editors retain their creating table and unique ownership across moves; destroy all editors before unloading the host.
class TextEditor {
public:
    TextEditor(const Client& client, const char* initial = "", uint32_t max_bytes = 4096, bool multiline = false) : api_(client.Api()) {
        if (api_.create_text_editor) handle_ = api_.create_text_editor(initial, max_bytes, multiline);
    }
    ~TextEditor() { Reset(); }
    TextEditor(const TextEditor&) = delete;
    TextEditor& operator=(const TextEditor&) = delete;
    TextEditor(TextEditor&& other) noexcept : api_(other.api_), handle_(std::exchange(other.handle_, 0)) {}
    TextEditor& operator=(TextEditor&& other) noexcept {
        if (this != &other) { Reset(); api_ = other.api_; handle_ = std::exchange(other.handle_, 0); }
        return *this;
    }
    uint32_t Draw(void* target, float x, float y, float w, float h, const CrimsonTextEditorStyle* style = nullptr) {
        return handle_ ? api_.draw_text_editor(handle_, target, x, y, w, h, style) : 0;
    }
    std::string GetText() const {
        const auto size = handle_ ? api_.get_text_editor_text(handle_, nullptr, 0) : 0;
        if (!size) return {};
        std::string text(size, '\0');
        if (api_.get_text_editor_text(handle_, text.data(), size) != size) return {};
        text.pop_back();
        return text;
    }
    bool SetText(const char* text) { return handle_ && api_.set_text_editor_text(handle_, text); }
    bool Focus() { return handle_ && api_.focus_text_editor(handle_); }
    static CrimsonTextEditorStyle DefaultStyle(const Client& client) {
        CrimsonTextEditorStyle style{};
        if (client.Api().default_text_editor_style) client.Api().default_text_editor_style(&style);
        return style;
    }
private:
    void Reset() { if (handle_ && api_.destroy_text_editor) api_.destroy_text_editor(std::exchange(handle_, 0)); }
    CrimsonModMenuApiV1 api_{};
    CrimsonTextEditorHandle handle_ = 0;
};
}

#pragma pop_macro("PlaySound")
#pragma pop_macro("DrawText")

namespace crimson {
using v1::Client;
using v1::Mod;
using v1::TextEditor;
using v1::LoadApi;
using v1::EnableHostPersistence;
using v1::GetStoredValue;
}
