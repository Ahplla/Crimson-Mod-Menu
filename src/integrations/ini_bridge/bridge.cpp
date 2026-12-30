// INI 桥接的显示模型与回调实现：ini/inimeta 到 Crimson Mod Menu 设置页的转换、值双向转换与保存写回
// Display model and callback implementation of the INI bridge: ini/inimeta to Crimson Mod Menu settings page conversion, two-way value conversion and save write-back
#include "bridge.h"

#include "bridge/cmm_i18n.h"
#include "crimson_mod_menu.hpp"

#include <windows.h>

#include <algorithm>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <unordered_set>

namespace cmm::ini_bridge {

const char kTabKey[] = "settings";
const char kAdvancedTabKey[] = "advanced";

namespace {

// 单个 mod 页面的条目上限，避免撑爆宿主的页签条目上限
// Per-mod page item cap, avoiding the host's tab item limit
constexpr std::size_t kMaxModelItems = 8000;
constexpr std::size_t kMaxDropdownOptions = 512;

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

// 消毒为合法的 CMM 键名：替换分隔符、裁剪、限长
// Sanitize into a valid CMM key name: replace delimiters, trim, cap length
std::string SanitizeKey(const std::string& raw, const std::string& fallback) {
    std::string out = raw;
    for (auto& c : out)
        if (c == '\r' || c == '\n' || c == '=' || c == '[' || c == ']' || c == ';' || c == '#') c = '_';
    out = Trim(out);
    if (out.empty()) out = fallback;
    if (out.size() > 200) out.resize(200);
    return out;
}

// 在已用集合中取唯一键（冲突时追加后缀）
// Take a unique key from the used set (suffix appended on collision)
std::string UniqueKey(std::string key, std::unordered_set<std::string>& used) {
    if (used.insert(key).second) return key;
    for (int suffix = 2;; ++suffix) {
        std::string candidate = key + "_" + std::to_string(suffix);
        if (used.insert(candidate).second) return candidate;
    }
}

// 多行文本按换行连接
// Join multiple lines with newlines
std::string JoinLines(const std::vector<std::string>& lines) {
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i) out += '\n';
        out += lines[i];
    }
    return out;
}

// 把注释行集合存入多语言文本（单语言无标签）
// Store comment lines into a localized text (single untagged language)
LocalizedText UntaggedLines(const std::vector<std::string>& lines) {
    LocalizedText text;
    text.untagged = lines;
    return text;
}

// 严格解析整数
// Strictly parse an integer
bool ParseInt64(const std::string& s, long long& out) {
    const std::string t = Trim(s);
    if (t.empty()) return false;
    const auto [end, error] = std::from_chars(t.data(), t.data() + t.size(), out);
    return error == std::errc{} && end == t.data() + t.size();
}

// 严格解析浮点
// Strictly parse a float
bool ParseDouble(const std::string& s, double& out) {
    const std::string t = Trim(s);
    if (t.empty()) return false;
    char* end = nullptr;
    out = std::strtod(t.c_str(), &end);
    return end == t.c_str() + t.size();
}

// 浮点格式化为最短往返字符串
// Format a float as the shortest round-trip string
std::string FormatDouble(double value) {
    char buffer[40];
    const auto [end, error] = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general);
    if (error != std::errc{}) return "0";
    return std::string(buffer, end);
}

// 布尔字符串判定
// Boolean string evaluation
bool IniStringToBool(const std::string& value, const InferredControl& control) {
    if (value == control.trueValue) return true;
    if (value == control.falseValue) return false;
    long long number = 0;
    if (ParseInt64(value, number)) return number != 0;
    const std::string lower = Lower(Trim(value));
    return lower == "true" || lower == "on" || lower == "yes";
}

// 键位 ini 字符串到 CMM 绑定串；失败返回 false（调用方回退文本控件）
// ini key string to a CMM binding string; returns false on failure (caller falls back to a text control)
bool KeyIniToBinding(const std::string& value, const std::string& format, std::string& outBinding) {
    const std::string t = Trim(value);
    if (t.empty()) { outBinding.clear(); return true; }
    long long code = 0;
    if (format == "vk") {
        if (!ParseInt64(t, code) || code < 1 || code > 255) return false;
        outBinding = crimson::binding_detail::KeyName(static_cast<unsigned>(code));
        return true;
    }
    if (format == "hex") {
        if (t.size() <= 2 || t[0] != '0' || (t[1] != 'x' && t[1] != 'X')) return false;
        char* end = nullptr;
        const unsigned long v = std::strtoul(t.c_str() + 2, &end, 16);
        if (end != t.c_str() + t.size() || v < 1 || v > 255) return false;
        outBinding = crimson::binding_detail::KeyName(static_cast<unsigned>(v));
        return true;
    }
    // name 形式（或未声明格式时按 name 尝试）
    // name form (or tried as name when the format is undeclared)
    crimson::Binding binding{};
    if (!crimson::ParseBinding(t, binding, false)) return false;
    outBinding = crimson::SerializeBinding(binding);
    return true;
}

// CMM 绑定串到键位 ini 字符串
// CMM binding string to an ini key string
std::string KeyBindingToIni(const std::string& bindingText, const std::string& format) {
    const std::string t = Trim(bindingText);
    if (t.empty()) return "";
    crimson::Binding binding{};
    if (!crimson::ParseBinding(t, binding, false) || !binding.code) return t;
    if (binding.modifiers == 0 && format == "vk") return std::to_string(binding.code);
    if (binding.modifiers == 0 && format == "hex") {
        char buffer[8];
        std::snprintf(buffer, sizeof(buffer), "0x%02X", binding.code);
        return buffer;
    }
    return crimson::SerializeBinding(binding);
}

// 下拉当前下标；未命中返回 -1
// Current dropdown index; -1 when unmatched
int DropdownIndex(const InferredControl& control, const std::string& value) {
    for (std::size_t i = 0; i < control.options.size(); ++i)
        if (control.options[i].value == value) return static_cast<int>(i);
    return -1;
}

// 有效控件种类：下拉值未命中时回退文本（保证当前值不被错误下标误代表）
// Effective control kind: an unmatched dropdown value falls back to text (so the current value is never misrepresented by a wrong index)
InferredKind EffectiveKind(const BridgeItem& item, const std::string& currentValue) {
    if (item.isNote) return InferredKind::Text;
    if (item.control.kind == InferredKind::Dropdown) {
        if (DropdownIndex(item.control, currentValue) < 0)
            return InferredKind::Text;
    }
    if (item.control.kind == InferredKind::Keybind) {
        std::string binding;
        if (!KeyIniToBinding(currentValue, item.control.keyFormat, binding)) return InferredKind::Text;
    }
    return item.control.kind;
}

// 按有效种类把 ini 字符串转换为 CMM 值
// Convert an ini string to a CMM value per the effective kind
CrimsonSettingValue IniToValue(const BridgeItem& item, InferredKind kind, const std::string& iniValue) {
    CrimsonSettingValue value{};
    switch (kind) {
    case InferredKind::Toggle:
        value.type = CRIMSON_VALUE_BOOL;
        value.bool_val = IniStringToBool(iniValue, item.control) ? 1 : 0;
        break;
    case InferredKind::Slider:
    case InferredKind::Number: {
        if (item.control.isInteger) {
            long long number = 0;
            ParseInt64(iniValue, number);
            number = std::clamp<long long>(number, -2147483647LL - 1, 2147483647LL);
            if (item.control.hasMin && item.control.hasMax && item.control.min < item.control.max)
                number = std::clamp<long long>(number, static_cast<long long>(item.control.min), static_cast<long long>(item.control.max));
            value.type = CRIMSON_VALUE_INT;
            value.int_val = static_cast<std::int32_t>(number);
        } else {
            double number = 0.0;
            ParseDouble(iniValue, number);
            if (item.control.hasMin && item.control.hasMax && item.control.min < item.control.max)
                number = std::clamp(number, item.control.min, item.control.max);
            value.type = CRIMSON_VALUE_FLOAT;
            value.float_val = static_cast<float>(number);
        }
        break;
    }
    case InferredKind::Dropdown: {
        const int index = DropdownIndex(item.control, iniValue);
        value.type = CRIMSON_VALUE_INT;
        value.int_val = index < 0 ? 0 : index;
        break;
    }
    case InferredKind::Keybind: {
        std::string binding;
        KeyIniToBinding(iniValue, item.control.keyFormat, binding);
        value.type = CRIMSON_VALUE_STRING;
        value.str_val = nullptr; // 调用方负责把字符串存进缓冲并回填指针
        // The caller stores the string in a buffer and fills the pointer back
        break;
    }
    default:
        value.type = CRIMSON_VALUE_STRING;
        value.str_val = nullptr;
        break;
    }
    return value;
}

// 按有效种类把 CMM 值转换回 ini 字符串
// Convert a CMM value back to an ini string per the effective kind
std::string ValueToIni(const BridgeItem& item, InferredKind kind, const CrimsonSettingValue& value) {
    switch (kind) {
    case InferredKind::Toggle:
        return value.bool_val ? item.control.trueValue : item.control.falseValue;
    case InferredKind::Slider:
    case InferredKind::Number:
        if (item.control.isInteger) return std::to_string(value.int_val);
        return FormatDouble(value.float_val);
    case InferredKind::Dropdown: {
        const int index = value.int_val;
        if (index >= 0 && static_cast<std::size_t>(index) < item.control.options.size())
            return item.control.options[static_cast<std::size_t>(index)].value;
        return "";
    }
    case InferredKind::Keybind:
        return KeyBindingToIni(value.str_val ? value.str_val : "", item.control.keyFormat);
    default:
        return value.str_val ? value.str_val : "";
    }
}

// 按语言解析文本；空时返回回退
// Resolve text by language; returns the fallback when empty
std::string ResolveOr(const LocalizedText& text, const std::string& lang, const std::string& fallback) {
    const std::string resolved = text.ResolveLine(lang);
    return resolved.empty() ? fallback : resolved;
}

// 找到模型中 itemKey 对应的项
// Find the model item matching itemKey
BridgeItem* FindItemInSections(std::vector<BridgeSection>& sections, const std::string& itemKey) {
    for (auto& section : sections)
        for (auto& item : section.items)
            if (item.itemKey == itemKey) return &item;
    return nullptr;
}

const BridgeItem* FindItemInSections(const std::vector<BridgeSection>& sections, const std::string& itemKey) {
    for (const auto& section : sections)
        for (const auto& item : section.items)
            if (item.itemKey == itemKey) return &item;
    return nullptr;
}

BridgeItem* FindItem(BridgeModel& model, const std::string& itemKey) {
    if (auto* item = FindItemInSections(model.sections, itemKey)) return item;
    return FindItemInSections(model.advancedSections, itemKey);
}
const BridgeItem* FindItem(const BridgeModel& model, const std::string& itemKey) {
    if (const auto* item = FindItemInSections(model.sections, itemKey)) return item;
    return FindItemInSections(model.advancedSections, itemKey);
}

} // namespace

std::string MakeModId(const std::wstring& iniPath) {
    // 保持 ASCII 路径的旧标识，并完整编码非 ASCII 字符。
    // Preserve existing ASCII path IDs and encode non-ASCII characters in full.
    std::wstring path = iniPath;
    for (auto& c : path) {
        if (c >= L'A' && c <= L'Z') c += L'a' - L'A';
        if (c == L'\\') c = L'/';
    }
    const int length = static_cast<int>(path.size());
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, path.data(), length, nullptr, 0, nullptr, nullptr);
    std::string normalized(bytes, '\0');
    if (bytes) WideCharToMultiByte(CP_UTF8, 0, path.data(), length, normalized.data(), bytes, nullptr, nullptr);
    std::uint64_t hash = 14695981039346656037ull;
    for (const unsigned char c : normalized) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    char buffer[24];
    std::snprintf(buffer, sizeof(buffer), "%016llx", static_cast<unsigned long long>(hash));
    return "ini_" + std::string(buffer);
}

unsigned long long FileWriteTime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) return 0;
    return (static_cast<unsigned long long>(data.ftLastWriteTime.dwHighDateTime) << 32) | data.ftLastWriteTime.dwLowDateTime;
}

void BuildModel(BridgeMod& mod) {
    mod.model.sections.clear();
    mod.model.advancedSections.clear();
    std::unordered_set<std::string> usedItemKeys;
    std::size_t totalItems = 0;

    // 按行号合并键、笔记与小组标题事件
    // Merge key, note and group-heading events by line number
    struct Event { std::size_t line; int type; std::size_t index; };
    std::vector<Event> events;
    for (std::size_t i = 0; i < mod.analysis.keys.size(); ++i) events.push_back({ mod.analysis.keys[i].lineIndex, 0, i });
    for (std::size_t i = 0; i < mod.analysis.notes.size(); ++i) events.push_back({ mod.analysis.notes[i].lineIndex, 1, i });
    for (std::size_t i = 0; i < mod.analysis.groups.size(); ++i) events.push_back({ mod.analysis.groups[i].lineIndex, 2, i });
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.line < b.line; });

    // 一般与高级两个页签各自维护独立的分组游标与去重状态
    // Maintain independent section cursors and deduplication state for the General and Advanced tabs
    struct TabBuilder {
        std::vector<BridgeSection>& sections;
        std::unordered_set<std::string> usedSectionKeys;
        std::string currentIniSection;
        int currentSection = -1;
        bool hasSection = false;
        std::unordered_map<std::string, int> groupSections;

        int EnsureSection(const IniMeta& meta, const std::string& iniSection) {
            if (hasSection && iniSection == currentIniSection) return currentSection;
            currentIniSection = iniSection;
            hasSection = true;
            groupSections.clear();
            const auto* metaSection = meta.FindSection(iniSection);
            if (metaSection && metaSection->hidden == TriState::True) {
                currentSection = -1;
                return -1;
            }
            BridgeSection section;
            section.sectionKey = UniqueKey(SanitizeKey(iniSection, "general"), usedSectionKeys);
            if (metaSection && !metaSection->label.Empty()) section.title = metaSection->label;
            else if (!iniSection.empty()) section.title.SetUntagged(FormatEnglishIdentifier(iniSection));
            // 顶部无名段的标题取本地化 General
            // The unnamed top section takes the localized General title
            sections.push_back(std::move(section));
            currentSection = static_cast<int>(sections.size()) - 1;
            return currentSection;
        }
    };

    TabBuilder normalBuilder{ mod.model.sections };
    TabBuilder advancedBuilder{ mod.model.advancedSections };
    auto builderFor = [&](bool isAdvanced) -> TabBuilder& {
        return isAdvanced ? advancedBuilder : normalBuilder;
    };

    for (const auto& event : events) {
        if (totalItems >= kMaxModelItems) break;
        if (event.type == 2) {
            // 小组标题：段内新分组
            // Group heading: a new in-section group
            const auto& group = mod.analysis.groups[event.index];
            const auto* metaSection = mod.meta.FindSection(group.section);
            TabBuilder& tb = builderFor(metaSection && metaSection->advanced == TriState::True);
            if (tb.EnsureSection(mod.meta, group.section) < 0) continue;
            BridgeSection section;
            section.sectionKey = UniqueKey("grp_" + SanitizeKey(group.name, "group"), tb.usedSectionKeys);
            section.title.SetUntagged(FormatEnglishIdentifier(group.name));
            tb.sections.push_back(std::move(section));
            tb.currentSection = static_cast<int>(tb.sections.size()) - 1;
            continue;
        }
        if (event.type == 1) {
            // 笔记行
            // Note row
            const auto& note = mod.analysis.notes[event.index];
            if (!mod.useComments) continue;
            const auto* metaSection = mod.meta.FindSection(note.section);
            TabBuilder& tb = builderFor(metaSection && metaSection->advanced == TriState::True);
            const int secIdx = tb.EnsureSection(mod.meta, note.section);
            if (secIdx < 0) continue;
            BridgeItem item;
            item.isNote = true;
            item.itemKey = UniqueKey("note_" + std::to_string(event.line), usedItemKeys);
            item.description = UntaggedLines(note.lines);
            item.readOnly = true;
            tb.sections[static_cast<std::size_t>(secIdx)].items.push_back(std::move(item));
            ++totalItems;
            continue;
        }
        // 键事件
        // Key event
        const auto& keyInfo = mod.analysis.keys[event.index];
        const auto* metaSection = mod.meta.FindSection(keyInfo.section);
        const IniMetaKey* metaKey = metaSection ? metaSection->FindKey(keyInfo.key) : nullptr;
        static const IniMetaKey kEmptyMeta;
        const IniMetaKey& metaRef = metaKey ? *metaKey : kEmptyMeta;
        // 键级 advanced 优先于段级 advanced；存在高级标记时路由到“高级”选项卡
        // Key-level advanced overrides section-level advanced; advanced items route to the Advanced tab
        const bool isAdvanced = metaRef.advanced != TriState::Unset
            ? (metaRef.advanced == TriState::True)
            : (metaSection && metaSection->advanced == TriState::True);
        TabBuilder& tb = builderFor(isAdvanced);
        const int secIdx = tb.EnsureSection(mod.meta, keyInfo.section);
        if (secIdx < 0) continue;

        BridgeItem item;
        item.iniSection = keyInfo.section;
        item.iniKey = keyInfo.key;
        item.control = InferControl(keyInfo, metaRef);
        // 标题：元数据 label 优先，否则对英文键名格式化加空格
        // Title: metadata label first, otherwise format the English key name with spaces
        if (!metaRef.label.Empty()) item.title = metaRef.label;
        else item.title.SetUntagged(FormatEnglishIdentifier(keyInfo.key));
        // 帮助全文：元数据 help 优先，否则注释块（若允许读取注释）
        // Full help: metadata help first, otherwise the comment block (when comments are read)
        if (!metaRef.help.Empty()) item.description = metaRef.help;
        else if (mod.useComments) item.description = UntaggedLines(keyInfo.helpLines);
        // 悬停提示仅来自显式 tooltip 字段
        // Hover tooltip comes only from an explicit tooltip field
        item.tooltip = metaRef.tooltip;
        item.hidden = metaRef.hidden == TriState::True;
        item.readOnly = metaRef.readonly == TriState::True;
        item.hasDefault = metaRef.hasDefault;
        item.defaultValue = metaRef.defaultValue;
        // 重启策略：键级 live=false 或重启短语必弹；mod 级或键级 live=true 不弹；默认弹出
        // Restart policy: key-level live=false or a restart phrase always prompts; mod- or key-level live=true never prompts; default prompts
        const bool keyLive = metaRef.live == TriState::True;
        const bool keyNeedsRestart = metaRef.live == TriState::False || item.control.restartPhrase;
        item.requiresRestart = keyNeedsRestart ? true : !(mod.modLive || keyLive);

        // 元数据 group 字段把键路由到命名小组
        // The metadata group field routes the key into a named group
        int targetSection = secIdx;
        if (!metaRef.group.Empty()) {
            const std::string groupName = metaRef.group.ResolveLine("eng");
            const auto found = tb.groupSections.find(groupName);
            if (found != tb.groupSections.end()) {
                targetSection = found->second;
            } else {
                BridgeSection section;
                section.sectionKey = UniqueKey("grp_" + SanitizeKey(groupName, "group"), tb.usedSectionKeys);
                section.title = metaRef.group;
                tb.sections.push_back(std::move(section));
                targetSection = static_cast<int>(tb.sections.size()) - 1;
                tb.groupSections.emplace(groupName, targetSection);
            }
        }
        // 设置项键：段名 + 键名保证跨页签唯一
        // Item key: section name plus key name guarantees uniqueness across tabs
        std::string rawKey = keyInfo.section.empty() ? keyInfo.key : keyInfo.section + "." + keyInfo.key;
        item.itemKey = UniqueKey(SanitizeKey(rawKey, "key"), usedItemKeys);
        tb.sections[static_cast<std::size_t>(targetSection)].items.push_back(std::move(item));
        ++totalItems;
    }
}

bool ReloadDocument(BridgeMod& mod) {
    IniDocument fresh;
    if (!fresh.LoadFromFile(mod.iniPath)) return false;
    mod.doc = std::move(fresh);
    mod.analysis = AnalyzeIni(mod.doc);
    mod.lastWriteTime = FileWriteTime(mod.iniPath);
    return true;
}

void ApplyPendingEdits(BridgeMod& mod) {
    // 待保存编辑盖在新内容之上
    // Pending edits are laid on top of the fresh content
    for (const auto& edit : mod.pendingEdits) {
        const auto* item = FindItem(mod.model, edit.first);
        if (!item || item->isNote) continue;
        mod.doc.SetValue(item->iniSection, item->iniKey, edit.second.value);
    }
}

std::vector<BridgeTooltip> CollectTooltips(BridgeMod& mod, const std::string& lang) {
    std::lock_guard lock(mod.mutex);
    std::vector<BridgeTooltip> out;
    auto collectFrom = [&](const char* tabKey, const std::vector<BridgeSection>& sections) {
        for (const auto& section : sections)
            for (const auto& item : section.items) {
                if (item.isNote || item.tooltip.Empty()) continue;
                const std::string text = item.tooltip.ResolveLine(lang);
                if (!text.empty()) out.push_back({ tabKey, item.itemKey, text });
            }
    };
    collectFrom(kTabKey, mod.model.sections);
    collectFrom(kAdvancedTabKey, mod.model.advancedSections);
    return out;
}

namespace {

// 回调使用的线程本地缓冲：宿主在回调返回后才深拷贝，指针必须保持有效。
// Thread-local callback buffers: the host deep-copies after the callback returns, so pointers must stay valid.
// 每段的条目数组独立存放于 deque 中，地址在后续追加时保持稳定。
// Each section's item array lives in its own deque element, keeping addresses stable across appends.
struct ContentBuffers {
    std::deque<std::string> strings;
    std::deque<std::vector<const char*>> optionArrays;
    std::deque<std::vector<CrimsonModSettingItem>> itemArrays;
    std::vector<CrimsonModSection> sections;

    const char* Keep(const std::string& s) {
        strings.push_back(s);
        return strings.back().c_str();
    }
    void Clear() {
        strings.clear();
        optionArrays.clear();
        itemArrays.clear();
        sections.clear();
    }
};

thread_local ContentBuffers t_content;
thread_local ContentBuffers t_info;

// 把 BridgeItem 填充为 CrimsonModSettingItem
// Fill a CrimsonModSettingItem from a BridgeItem
void FillItem(ContentBuffers& buffers, const BridgeMod& mod, const BridgeItem& item, const std::string& lang,
              CrimsonModSettingItem& out) {
    std::memset(&out, 0, sizeof(out));
    const std::string currentIni = item.isNote ? std::string() : ([&] {
        std::string v;
        mod.doc.GetValue(item.iniSection, item.iniKey, v);
        return v;
    })();
    InferredKind kind = EffectiveKind(item, currentIni);
    // 纯文本值模式：所有控件强制为原始文本输入框
    // Plain-text mode: every control is forced to a raw text input
    if (mod.plainText && !item.isNote) kind = InferredKind::Text;

    out.key = buffers.Keep(item.itemKey);
    out.title = buffers.Keep(item.isNote ? std::string() : ResolveOr(item.title, lang, FormatEnglishIdentifier(item.iniKey)));
    out.description = buffers.Keep(item.description.ResolveLine(lang));
    out.read_only = item.readOnly ? 1 : 0;
    out.hidden = item.hidden ? 1 : 0;
    out.requires_restart = item.requiresRestart ? 1 : 0;

    const auto fillValue = [&](CrimsonSettingValue& target, const std::string& iniValue) {
        target = IniToValue(item, kind, iniValue);
        if (target.type == CRIMSON_VALUE_STRING) {
            std::string text;
            if (kind == InferredKind::Keybind) KeyIniToBinding(iniValue, item.control.keyFormat, text);
            else text = iniValue;
            target.str_val = buffers.Keep(text);
        }
    };

    switch (kind) {
    case InferredKind::Toggle:
        out.control_type = CRIMSON_CONTROL_TOGGLE;
        break;
    case InferredKind::Slider:
        out.control_type = CRIMSON_CONTROL_SLIDER;
        out.constraints.min_value = static_cast<float>(item.control.min);
        out.constraints.max_value = static_cast<float>(item.control.max);
        out.constraints.step = static_cast<float>(item.control.step > 0.0 ? item.control.step : (item.control.isInteger ? 1.0 : 0.01));
        out.constraints.is_integer = item.control.isInteger ? 1 : 0;
        break;
    case InferredKind::Number:
        out.control_type = CRIMSON_CONTROL_NUMBER;
        // 未声明范围时给有限且不过界的 Defaults；整数边界取可精确表示的浮点，避免圆到 2^31 越过宿主校验
        // Undeclared ranges get finite in-bounds defaults; integer bounds use exactly representable floats to avoid rounding past the host's 2^31 check
        out.constraints.min_value = static_cast<float>(item.control.hasMin ? item.control.min : (item.control.isInteger ? -2147483648.0 : -1.0e30));
        out.constraints.max_value = static_cast<float>(item.control.hasMax ? item.control.max : (item.control.isInteger ? 2147483392.0 : 1.0e30));
        out.constraints.step = static_cast<float>(item.control.step > 0.0 ? item.control.step : (item.control.isInteger ? 1.0 : 0.01));
        out.constraints.is_integer = item.control.isInteger ? 1 : 0;
        break;
    case InferredKind::Dropdown: {
        out.control_type = CRIMSON_CONTROL_DROPDOWN;
        const auto count = std::min(item.control.options.size(), kMaxDropdownOptions);
        buffers.optionArrays.push_back({});
        auto& array = buffers.optionArrays.back();
        array.reserve(count);
        for (std::size_t i = 0; i < count; ++i)
            array.push_back(buffers.Keep(ResolveOr(item.control.options[i].label, lang, item.control.options[i].value)));
        out.constraints.options = array.data();
        out.constraints.option_count = static_cast<std::uint32_t>(count);
        break;
    }
    case InferredKind::Keybind:
        out.control_type = CRIMSON_CONTROL_KEYBIND;
        out.constraints.max_length = 64;
        break;
    default:
        out.control_type = item.isNote ? CRIMSON_CONTROL_LONG_TEXT : CRIMSON_CONTROL_TEXT;
        out.constraints.max_length = item.isNote ? 0 : 1024;
        break;
    }

    if (item.isNote) {
        out.control_type = CRIMSON_CONTROL_LONG_TEXT;
        out.read_only = 1;
        return;
    }
    fillValue(out.current_value, currentIni);
    // 默认值：声明了才使用声明值，否则镜像当前值（重置退化为撤销未保存编辑）
    // Default value: the declared value when declared, otherwise mirrors the current value (reset degrades to undoing unsaved edits)
    fillValue(out.default_value, item.hasDefault ? item.defaultValue : currentIni);
}

} // namespace

std::string FormatEnglishIdentifier(const std::string& raw) {
    if (raw.empty()) return raw;
    // 含空白或非 ASCII 字符时不拆分，保留原样
    // Keep strings that already contain whitespace or non-ASCII bytes unchanged
    for (const unsigned char c : raw) {
        if (c == ' ' || c == '\t' || c >= 0x80) return raw;
    }
    std::string out;
    out.reserve(raw.size() + 8);
    bool wordStart = true;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        if (c == '_' || c == '-') {
            if (!out.empty() && out.back() != ' ') out.push_back(' ');
            wordStart = true;
            continue;
        }
        const bool isUpper = std::isupper(c) != 0;
        const bool isLower = std::islower(c) != 0;
        if (!out.empty() && out.back() != ' ' && isUpper) {
            const unsigned char prev = static_cast<unsigned char>(raw[i - 1]);
            const bool prevLower = std::islower(prev) != 0;
            const bool prevUpper = std::isupper(prev) != 0;
            const bool nextLower = (i + 1 < raw.size()) &&
                (std::islower(static_cast<unsigned char>(raw[i + 1])) != 0);
            if (prevLower || (prevUpper && nextLower)) {
                out.push_back(' ');
                wordStart = true;
            }
        }
        if (wordStart && isLower) {
            out.push_back(static_cast<char>(std::toupper(c)));
        } else {
            out.push_back(static_cast<char>(c));
        }
        wordStart = false;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out.empty() ? raw : out;
}

int BridgeGetInfo(const char* lang, CrimsonModInfo* out, void* userData) {
    if (!out || !userData) return 0;
    auto& mod = *static_cast<BridgeMod*>(userData);
    std::lock_guard lock(mod.mutex);
    const std::string language = lang ? lang : "eng";
    t_info.Clear();
    const std::string name = ResolveOr(mod.meta.name, language, FormatEnglishIdentifier(mod.iniBaseName));
    std::string description = mod.meta.description.ResolveLine(language);
    if (description.empty() && mod.useComments) description = JoinLines(mod.analysis.topComments);
    out->mod_name = t_info.Keep(name);
    out->mod_description = t_info.Keep(description);
    return 1;
}

int BridgeGetTabs(const char* lang, CrimsonModTabList* out, void* userData) {
    if (!out || !userData) return 0;
    auto& mod = *static_cast<BridgeMod*>(userData);
    std::lock_guard lock(mod.mutex);
    const std::string language = lang ? lang : "eng";
    t_info.Clear();
    static thread_local CrimsonModTabDescriptor t_tabs[2];
    std::uint32_t count = 0;
    if (!mod.model.sections.empty() || mod.model.advancedSections.empty()) {
        t_tabs[count].key = kTabKey;
        t_tabs[count].title = t_info.Keep(cmm::I18nManager::Instance().GetTextForLanguage(language, "cmm_ini_tab_settings", "General"));
        ++count;
    }
    if (!mod.model.advancedSections.empty()) {
        t_tabs[count].key = kAdvancedTabKey;
        t_tabs[count].title = t_info.Keep(cmm::I18nManager::Instance().GetTextForLanguage(language, "cmm_ini_tab_advanced", "Advanced"));
        ++count;
    }
    out->tabs = t_tabs;
    out->tab_count = count;
    return 1;
}

int BridgeGetContent(const char* tabKey, const char* lang, CrimsonModTabContent* out, void* userData) {
    if (!out || !userData || !tabKey) return 0;
    const bool isNormal = std::strcmp(tabKey, kTabKey) == 0;
    const bool isAdvanced = std::strcmp(tabKey, kAdvancedTabKey) == 0;
    if (!isNormal && !isAdvanced) return 0;
    auto& mod = *static_cast<BridgeMod*>(userData);
    std::lock_guard lock(mod.mutex);
    const std::string language = lang ? lang : "eng";
    t_content.Clear();
    const auto& sourceSections = isAdvanced ? mod.model.advancedSections : mod.model.sections;
    for (const auto& section : sourceSections) {
        if (section.items.empty()) continue;
        t_content.itemArrays.push_back({});
        auto& itemArray = t_content.itemArrays.back();
        itemArray.reserve(section.items.size());
        for (const auto& item : section.items) {
            itemArray.emplace_back();
            FillItem(t_content, mod, item, language, itemArray.back());
        }
        CrimsonModSection cSection{};
        cSection.key = t_content.Keep(section.sectionKey);
        cSection.title = t_content.Keep(ResolveOr(section.title, language,
            cmm::I18nManager::Instance().GetTextForLanguage(language, "cmm_ini_section_general", "General")));
        cSection.items = itemArray.data();
        cSection.item_count = static_cast<std::uint32_t>(itemArray.size());
        t_content.sections.push_back(cSection);
    }
    out->sections = t_content.sections.data();
    out->section_count = static_cast<std::uint32_t>(t_content.sections.size());
    return 1;
}

int BridgeGetHomepage(const char* lang, CrimsonModHomepage* out, void* userData) {
    if (!out || !userData) return 0;
    auto& mod = *static_cast<BridgeMod*>(userData);
    std::lock_guard lock(mod.mutex);
    const std::string language = lang ? lang : "eng";
    t_info.Clear();
    out->title = t_info.Keep(ResolveOr(mod.meta.name, language, FormatEnglishIdentifier(mod.iniBaseName)));
    out->summary = t_info.Keep(mod.meta.description.ResolveLine(language));
    out->author = t_info.Keep(mod.meta.author);
    out->version = t_info.Keep(mod.meta.version);
    out->url = t_info.Keep(mod.meta.url);
    return 1;
}

static void StageEdit(BridgeMod& mod, const BridgeItem& item, const std::string& value) {
    auto [it, inserted] = mod.pendingEdits.try_emplace(item.itemKey);
    if (inserted) {
        std::string original;
        if (mod.doc.GetValue(item.iniSection, item.iniKey, original)) it->second.original = original;
    }
    it->second.value = value;
    mod.doc.SetValue(item.iniSection, item.iniKey, value);
    if (it->second.original == value) mod.pendingEdits.erase(it);
}

void BridgeSettingChanged(const char* tabKey, const char* itemKey, const CrimsonSettingValue* value, void* userData) {
    if (!itemKey || !value || !userData) return;
    auto& mod = *static_cast<BridgeMod*>(userData);
    std::lock_guard lock(mod.mutex);
    auto* item = FindItem(mod.model, itemKey);
    if (!item || item->isNote || item->readOnly) return;
    std::string currentIni;
    mod.doc.GetValue(item->iniSection, item->iniKey, currentIni);
    InferredKind kind = EffectiveKind(*item, currentIni);
    if (mod.plainText) kind = InferredKind::Text;
    const std::string iniValue = ValueToIni(*item, kind, *value);
    StageEdit(mod, *item, iniValue);
}

int BridgeDiscard(const char* const*, std::uint32_t, void* userData) {
    if (!userData) return 0;
    auto& mod = *static_cast<BridgeMod*>(userData);
    std::lock_guard lock(mod.mutex);
    IniDocument fresh;
    if (!fresh.LoadFromFile(mod.iniPath)) return 0;
    mod.doc = std::move(fresh);
    mod.pendingEdits.clear();
    return 1;
}

static bool SavePendingEdits(BridgeMod& mod) {
    // 锁覆盖读取、合并和提交，后续编辑留到下一次保存。
    // Serialize read, merge and commit so later edits stay pending for the next save.
    std::lock_guard lock(mod.mutex);
    if (mod.pendingEdits.empty()) return true;
    const auto stamp = FileWriteTime(mod.iniPath);
    IniDocument diskDoc;
    if (!stamp || !diskDoc.LoadFromFile(mod.iniPath)) return false;
    for (const auto& [key, edit] : mod.pendingEdits) {
        const auto* item = FindItem(mod.model, key);
        if (!item || item->isNote || item->readOnly) return false;
        std::string value;
        const bool found = diskDoc.GetValue(item->iniSection, item->iniKey, value);
        if (found && value == edit.value) continue;
        if (found != edit.original.has_value() || (found && value != *edit.original)) return false;
        diskDoc.SetValue(item->iniSection, item->iniKey, edit.value);
    }
    if (FileWriteTime(mod.iniPath) != stamp || !diskDoc.SaveToFile(mod.iniPath)) return false;
    mod.doc = std::move(diskDoc);
    mod.pendingEdits.clear();
    mod.lastWriteTime = stamp == mod.lastWriteTime.load() ? FileWriteTime(mod.iniPath) : 0;
    return true;
}

void BridgeSaveConfig(const CrimsonModConfigEntry*, unsigned int, void* userData) {
    if (!userData || SavePendingEdits(*static_cast<BridgeMod*>(userData))) return;
    CrimsonModMenuApiV1 api{};
    if (CrimsonModMenu_GetApi(1, &api, sizeof(api)) && CRIMSON_API_HAS(api, report_save_failure))
        api.report_save_failure(userData);
}

void BridgeResetDefaults(const char* tabKey, void* userData) {
    if (!userData) return;
    auto& mod = *static_cast<BridgeMod*>(userData);
    std::lock_guard lock(mod.mutex);
    auto resetSections = [&](std::vector<BridgeSection>& sections) {
        for (auto& section : sections)
            for (auto& item : section.items) {
                if (item.isNote || item.readOnly || !item.hasDefault) continue;
                StageEdit(mod, item, item.defaultValue);
            }
    };
    if (!tabKey || std::strcmp(tabKey, kTabKey) == 0) resetSections(mod.model.sections);
    if (!tabKey || std::strcmp(tabKey, kAdvancedTabKey) == 0) resetSections(mod.model.advancedSections);
}

} // namespace cmm::ini_bridge
