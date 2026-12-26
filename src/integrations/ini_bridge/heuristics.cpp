// INI 桥接的注释阅读自动推断引擎实现：仿照 INI Master 从注释布局与值形状推断开关、下拉、滑块与键位
// Comment-reading inference engine implementation for the INI bridge: infers toggles, dropdowns, sliders and keybinds from comment layouts and value shapes, mirroring INI Master
#include "heuristics.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace cmm::ini_bridge {
namespace {

// 小写化
// Lowercase a string
std::string Lower(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// 裁剪首尾空白
// Trim leading and trailing whitespace
std::string Trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

// 严格解析整数
// Strictly parse an integer
bool ParseInt(const std::string& s, long long& out) {
    const std::string t = Trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const long long v = std::strtoll(t.c_str(), &end, 10);
    if (errno != 0 || end != t.c_str() + t.size()) return false;
    out = v;
    return true;
}

// 严格解析浮点
// Strictly parse a float
bool ParseFloat(const std::string& s, double& out) {
    const std::string t = Trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    errno = 0;
    const double v = std::strtod(t.c_str(), &end);
    if (errno != 0 || end != t.c_str() + t.size()) return false;
    out = v;
    return true;
}

// 判断键名是否像开关（Enabled、ShowHud、HookXInput 一类）
// Whether the key name looks like a switch (Enabled, ShowHud, HookXInput style)
bool LooksLikeSwitch(const std::string& keyName) {
    const std::string lower = Lower(keyName);
    if (lower.find("enable") != std::string::npos) return true;
    if (lower.find("disable") != std::string::npos) return true;
    static const char* kPrefixes[] = { "show", "hook", "use", "is", "has", "allow", "force" };
    for (const char* prefix : kPrefixes)
        if (lower.rfind(prefix, 0) == 0) return true;
    return false;
}

// 判断键名是否像热键（MenuKey、KeyToggle、ToggleKey 一类）
// Whether the key name looks like a hotkey (MenuKey, KeyToggle, ToggleKey style)
bool LooksLikeHotkey(const std::string& keyName) {
    const std::string lower = Lower(keyName);
    if (lower.find("hotkey") != std::string::npos) return true;
    if (lower.size() >= 3 && lower.compare(lower.size() - 3, 3, "key") == 0) return true;
    if (lower.find("keytoggle") != std::string::npos) return true;
    if (lower.rfind("key_", 0) == 0) return true;
    return false;
}

// 判断值是否像键位：十进制 VK、0x 十六进制或键名（含修饰键）
// Whether the value looks like a key: decimal VK, 0x hex, or a key name (with modifiers)
bool LooksLikeKeyValue(const std::string& value, std::string& format) {
    const std::string t = Trim(value);
    if (t.empty()) return false;
    long long number = 0;
    if (ParseInt(t, number)) {
        if (number >= 1 && number <= 255) { format = "vk"; return true; }
        return false;
    }
    if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
        char* end = nullptr;
        const unsigned long v = std::strtoul(t.c_str() + 2, &end, 16);
        if (end == t.c_str() + t.size() && v >= 1 && v <= 255) { format = "hex"; return true; }
        return false;
    }
    // 键名形式：以 + 连接的修饰键与主键
    // Name form: modifiers and main key joined with '+'
    std::size_t pos = 0;
    bool seenMain = false;
    while (pos <= t.size()) {
        const auto next = t.find('+', pos);
        const std::string token = Lower(Trim(t.substr(pos, next == std::string::npos ? std::string::npos : next - pos)));
        if (token.empty()) return false;
        const bool modifier = token == "ctrl" || token == "control" || token == "alt" || token == "shift" || token == "win";
        if (!modifier) {
            if (seenMain) return false;
            seenMain = true;
            // 主键：单字母/数字、F1-F24 或常见键名
            // Main key: single letter/digit, F1-F24, or a common key name
            if (token.size() == 1 && std::isalnum(static_cast<unsigned char>(token[0]))) {
                // 合法
            } else if (token.size() >= 2 && token[0] == 'f' && std::isdigit(static_cast<unsigned char>(token[1]))) {
                // F1-F24
            } else {
                static const char* kNames[] = { "escape", "esc", "space", "tab", "enter", "backspace", "insert", "delete",
                    "home", "end", "pageup", "pagedown", "left", "right", "up", "down", "capslock", "numlock",
                    "printscreen", "pause", "scrolllock", "minus", "plus", "comma", "period", "slash", "backslash",
                    "semicolon", "quote", "backtick", "leftbracket", "rightbracket" };
                bool known = false;
                for (const char* name : kNames) if (token == name) { known = true; break; }
                if (!known) return false;
            }
        }
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    if (!seenMain) return false;
    format = "name";
    return true;
}

// 从帮助行中解析缩进的“值  标签”行，返回选项；占位行（<...>）置 custom
// Parse indented "value  label" rows from help lines into options; a placeholder row (<...>) sets custom
void ParseIndentedOptions(const std::vector<std::string>& helpLines, std::vector<IniMetaOption>& options, bool& custom) {
    options.clear();
    custom = false;
    for (const auto& raw : helpLines) {
        // 必须以空白缩进开头
        // Must start with whitespace indentation
        if (raw.empty() || (raw[0] != ' ' && raw[0] != '\t')) continue;
        const std::string line = Trim(raw);
        if (line.empty()) continue;
        if (line.front() == '<' && line.back() == '>') { custom = true; continue; }
        // 值与标签之间隔两个以上空白
        // Value and label separated by two or more whitespace chars
        std::size_t sep = std::string::npos;
        for (std::size_t i = 0; i + 1 < line.size(); ++i) {
            if ((line[i] == ' ' || line[i] == '\t') && (line[i + 1] == ' ' || line[i + 1] == '\t')) { sep = i; break; }
        }
        if (sep == std::string::npos) continue;
        IniMetaOption option;
        option.value = Trim(line.substr(0, sep));
        option.label.SetUntagged(Trim(line.substr(sep + 1)));
        if (option.value.empty()) continue;
        options.push_back(std::move(option));
    }
}

// 从单行帮助中解析内联布局：0 = A, 1 = B 或 0: A | 1: B
// Parse inline layouts from a single help line: 0 = A, 1 = B or 0: A | 1: B
void ParseInlineOptions(const std::string& line, std::vector<IniMetaOption>& options) {
    options.clear();
    // 按 , 或 | 切分段
    // Split segments by ',' or '|'
    std::vector<std::string> segments;
    std::size_t pos = 0;
    while (pos <= line.size()) {
        const auto next = line.find_first_of(",|", pos);
        segments.push_back(Trim(line.substr(pos, next == std::string::npos ? std::string::npos : next - pos)));
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    if (segments.size() < 2) return;
    std::vector<IniMetaOption> parsed;
    for (const auto& segment : segments) {
        // 段内找 = 或 :
        // Find '=' or ':' inside the segment
        const auto eq = segment.find('=');
        const auto colon = segment.find(':');
        const auto sep = eq != std::string::npos ? eq : colon;
        if (sep == std::string::npos) return;
        IniMetaOption option;
        option.value = Trim(segment.substr(0, sep));
        option.label.SetUntagged(Trim(segment.substr(sep + 1)));
        if (option.value.empty() || option.label.untagged.empty()) return;
        // 值必须像数值或单词，避免把普通句子误判为选项
        // The value must look numeric or word-like to avoid misreading ordinary sentences as options
        long long n = 0;
        double f = 0.0;
        if (!ParseInt(option.value, n) && !ParseFloat(option.value, f)) {
            if (option.value.find(' ') != std::string::npos) return;
        }
        parsed.push_back(std::move(option));
    }
    options = std::move(parsed);
}

// 从帮助文本中解析范围：1-100 或 100 to 10000
// Parse a range from help text: 1-100 or 100 to 10000
bool ParseRange(const std::vector<std::string>& helpLines, double& outMin, double& outMax) {
    for (const auto& raw : helpLines) {
        const std::string line = Lower(raw);
        // "N to M" 形式
        // "N to M" form
        const auto toPos = line.find(" to ");
        if (toPos != std::string::npos) {
            // 取 to 前的数字串与 to 后的数字串
            // Take the number before and after " to "
            std::size_t beginA = toPos;
            while (beginA > 0 && (std::isdigit(static_cast<unsigned char>(line[beginA - 1])) || line[beginA - 1] == '.' || line[beginA - 1] == '-')) --beginA;
            std::size_t endB = toPos + 4;
            while (endB < line.size() && (std::isdigit(static_cast<unsigned char>(line[endB])) || line[endB] == '.')) ++endB;
            double a = 0.0, b = 0.0;
            if (beginA < toPos && ParseFloat(line.substr(beginA, toPos - beginA), a) &&
                endB > toPos + 4 && ParseFloat(line.substr(toPos + 4, endB - toPos - 4), b)) {
                outMin = a; outMax = b;
                return true;
            }
        }
        // "N-M" 形式（数字-数字，避免匹配连字符单词）
        // "N-M" form (digit-dash-digit, avoiding hyphenated words)
        for (std::size_t i = 1; i + 1 < line.size(); ++i) {
            if (line[i] != '-') continue;
            if (!std::isdigit(static_cast<unsigned char>(line[i - 1])) || !std::isdigit(static_cast<unsigned char>(line[i + 1]))) continue;
            std::size_t beginA = i;
            while (beginA > 0 && (std::isdigit(static_cast<unsigned char>(line[beginA - 1])) || line[beginA - 1] == '.')) --beginA;
            std::size_t endB = i + 1;
            while (endB < line.size() && (std::isdigit(static_cast<unsigned char>(line[endB])) || line[endB] == '.')) ++endB;
            double a = 0.0, b = 0.0;
            if (ParseFloat(line.substr(beginA, i - beginA), a) && ParseFloat(line.substr(i + 1, endB - i - 1), b)) {
                outMin = a; outMax = b;
                return true;
            }
        }
    }
    return false;
}

// 帮助文本首行是否以 "1 turns"/"1 makes" 一类开头
// Whether the first help line starts with a "1 turns"/"1 makes" style phrase
bool HelpStartsWithOneTurns(const std::vector<std::string>& helpLines) {
    for (const auto& raw : helpLines) {
        const std::string line = Lower(Trim(raw));
        if (line.empty()) continue;
        return line.rfind("1 turns", 0) == 0 || line.rfind("1 makes", 0) == 0 ||
               line.rfind("1 enables", 0) == 0 || line.rfind("1 disables", 0) == 0;
    }
    return false;
}

} // namespace

bool HasRestartPhrase(const std::vector<std::string>& helpLines) {
    for (const auto& raw : helpLines) {
        const std::string line = Lower(raw);
        if (line.find("takes effect next start") != std::string::npos) return true;
        if (line.find("take effect next start") != std::string::npos) return true;
        if (line.find("requires a restart") != std::string::npos) return true;
        if (line.find("requires restart") != std::string::npos) return true;
        if (line.find("next launch") != std::string::npos) return true;
        if (line.find("after restart") != std::string::npos) return true;
    }
    return false;
}

bool HasLivePhrase(const std::vector<std::string>& helpLines) {
    for (const auto& raw : helpLines) {
        const std::string line = Lower(raw);
        if (line.find("picked up while the game runs") != std::string::npos) return true;
        if (line.find("applied while the game runs") != std::string::npos) return true;
        if (line.find("takes effect immediately") != std::string::npos) return true;
        if (line.find("rereads its ini") != std::string::npos) return true;
    }
    return false;
}

InferredControl InferControl(const IniKeyInfo& keyInfo, const IniMetaKey& meta) {
    InferredControl out;
    out.live = meta.live;
    out.restartPhrase = HasRestartPhrase(keyInfo.helpLines);

    // 第一优先级：元数据声明的类型
    // First priority: the type declared in metadata
    if (meta.type != IniMetaType::Unknown) {
        out.hasMin = meta.hasMin; out.min = meta.min;
        out.hasMax = meta.hasMax; out.max = meta.max;
        out.step = meta.hasStep ? meta.step : 0.0;
        out.options = meta.options;
        out.custom = meta.custom == TriState::True;
        out.trueValue = meta.trueValue;
        out.falseValue = meta.falseValue;
        out.keyFormat = meta.format;
        switch (meta.type) {
        case IniMetaType::Bool: out.kind = InferredKind::Toggle; return out;
        case IniMetaType::Int:
            out.isInteger = true;
            out.kind = (meta.hasMin && meta.hasMax) ? InferredKind::Slider : InferredKind::Number;
            return out;
        case IniMetaType::Float:
            out.isInteger = false;
            out.kind = (meta.hasMin && meta.hasMax) ? InferredKind::Slider : InferredKind::Number;
            return out;
        case IniMetaType::Enum: out.kind = InferredKind::Dropdown; return out;
        case IniMetaType::Key: out.kind = InferredKind::Keybind; return out;
        case IniMetaType::String: out.kind = InferredKind::Text; return out;
        default: break;
        }
    }

    const std::string value = Trim(keyInfo.value);
    const std::string lowerValue = Lower(value);

    // 布尔词
    // Boolean words
    if (lowerValue == "true" || lowerValue == "false") {
        out.kind = InferredKind::Toggle;
        out.trueValue = "true"; out.falseValue = "false";
        return out;
    }
    if (lowerValue == "on" || lowerValue == "off") {
        out.kind = InferredKind::Toggle;
        out.trueValue = "on"; out.falseValue = "off";
        return out;
    }
    if (lowerValue == "yes" || lowerValue == "no") {
        out.kind = InferredKind::Toggle;
        out.trueValue = "yes"; out.falseValue = "no";
        return out;
    }

    // 注释中的选项布局优先于数值推断
    // Option layouts in comments take priority over numeric inference
    std::vector<IniMetaOption> indented;
    bool custom = false;
    ParseIndentedOptions(keyInfo.helpLines, indented, custom);
    if (indented.size() >= 2) {
        // 两个 0/1 短标签行成为复选框
        // Two 0/1 rows with short labels become a checkbox
        if (indented.size() == 2 && (indented[0].value == "0" || indented[0].value == "1") &&
            (indented[1].value == "0" || indented[1].value == "1") && indented[0].value != indented[1].value) {
            out.kind = InferredKind::Toggle;
            out.trueValue = "1"; out.falseValue = "0";
            return out;
        }
        out.kind = InferredKind::Dropdown;
        out.options = std::move(indented);
        out.custom = custom;
        return out;
    }
    for (const auto& helpLine : keyInfo.helpLines) {
        std::vector<IniMetaOption> inlineOptions;
        ParseInlineOptions(helpLine, inlineOptions);
        if (inlineOptions.size() >= 2) {
            out.kind = InferredKind::Dropdown;
            out.options = std::move(inlineOptions);
            return out;
        }
    }

    // 0/1 值配合开关型键名或 "1 turns..." 帮助成为复选框
    // A 0/1 value with a switch-like key name or a "1 turns..." help becomes a checkbox
    if (value == "0" || value == "1") {
        if (LooksLikeSwitch(keyInfo.key) || HelpStartsWithOneTurns(keyInfo.helpLines)) {
            out.kind = InferredKind::Toggle;
            out.trueValue = "1"; out.falseValue = "0";
            return out;
        }
    }

    // 热键型键名 + 键位值
    // Hotkey-like key name with a key value
    if (LooksLikeHotkey(keyInfo.key)) {
        std::string format;
        if (LooksLikeKeyValue(value, format)) {
            out.kind = InferredKind::Keybind;
            out.keyFormat = format;
            return out;
        }
    }

    // 帮助中的范围成为滑块
    // A range in the help becomes a slider
    double rangeMin = 0.0, rangeMax = 0.0;
    long long intValue = 0;
    double floatValue = 0.0;
    const bool isInt = ParseInt(value, intValue);
    const bool isFloat = !isInt && ParseFloat(value, floatValue);
    if (ParseRange(keyInfo.helpLines, rangeMin, rangeMax) && rangeMin < rangeMax && (isInt || isFloat)) {
        out.kind = InferredKind::Slider;
        out.hasMin = true; out.min = rangeMin;
        out.hasMax = true; out.max = rangeMax;
        out.isInteger = isInt;
        return out;
    }

    // 数值形状
    // Numeric shapes
    if (isInt) {
        out.kind = InferredKind::Number;
        out.isInteger = true;
        return out;
    }
    if (isFloat) {
        out.kind = InferredKind::Number;
        out.isInteger = false;
        return out;
    }

    // 兜底文本
    // Fallback text
    out.kind = InferredKind::Text;
    return out;
}

} // namespace cmm::ini_bridge
