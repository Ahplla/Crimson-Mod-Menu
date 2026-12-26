// INI Bridge 的 inimeta 元数据实现：多语言文本解析、JSON 与 ;@ 指令解析、内嵌资源读取、逐字段合并
// inimeta metadata implementation for the INI bridge: localized text resolution, JSON and ;@ directive parsing, embedded resource reading, field-wise merge
#include "inimeta.h"

#include "ini_analysis.h"
#include "json_mini.h"

#include <windows.h>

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

// 字符串到三态布尔
// String to tri-state boolean
TriState ToTriState(const std::string& value) {
    const std::string v = Lower(Trim(value));
    if (v == "1" || v == "true" || v == "yes" || v == "on") return TriState::True;
    if (v == "0" || v == "false" || v == "no" || v == "off") return TriState::False;
    return TriState::Unset;
}

// JSON 值到三态布尔
// JSON value to tri-state boolean
TriState ToTriState(const JsonValue& v) {
    if (v.type == JsonValue::Type::Bool) return v.boolean ? TriState::True : TriState::False;
    if (v.type == JsonValue::Type::Number) return v.number != 0.0 ? TriState::True : TriState::False;
    if (v.type == JsonValue::Type::String) return ToTriState(v.str);
    return TriState::Unset;
}

// JSON 值到多语言文本：字符串、字符串数组或按语言键控的对象
// JSON value to localized text: a string, an array of strings, or an object keyed by language
void TextFromJson(const JsonValue& v, LocalizedText& out) {
    out.Clear();
    if (v.type == JsonValue::Type::String) {
        out.untagged.push_back(v.str);
        return;
    }
    if (v.type == JsonValue::Type::Array) {
        for (const auto& item : v.array)
            if (item.type == JsonValue::Type::String) out.untagged.push_back(item.str);
        return;
    }
    if (v.type == JsonValue::Type::Object) {
        for (const auto& member : v.object) {
            std::vector<std::string> lines;
            if (member.second.type == JsonValue::Type::String) lines.push_back(member.second.str);
            else if (member.second.type == JsonValue::Type::Array)
                for (const auto& item : member.second.array)
                    if (item.type == JsonValue::Type::String) lines.push_back(item.str);
            if (!lines.empty()) out.byLang.emplace_back(Lower(member.first), std::move(lines));
        }
    }
}

// JSON 值到字符串（仅字符串与数字）
// JSON value to string (strings and numbers only)
std::string StringFromJson(const JsonValue& v) {
    if (v.type == JsonValue::Type::String) return v.str;
    if (v.type == JsonValue::Type::Number) return v.numberRaw;
    return {};
}

// 解析 options 字段：对象数组、键值对象或 "0:Low|1:High" 字符串
// Parse the options field: an array of objects, a value-to-label object, or a "0:Low|1:High" string
void OptionsFromJson(const JsonValue& v, std::vector<IniMetaOption>& out) {
    out.clear();
    if (v.type == JsonValue::Type::String) {
        // "0:Low|1:High" 形式
        // "0:Low|1:High" form
        std::size_t pos = 0;
        while (pos <= v.str.size()) {
            const auto next = v.str.find('|', pos);
            const std::string part = v.str.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
            const auto colon = part.find(':');
            if (colon != std::string::npos) {
                IniMetaOption option;
                option.value = Trim(part.substr(0, colon));
                option.label.SetUntagged(Trim(part.substr(colon + 1)));
                if (!option.value.empty()) out.push_back(std::move(option));
            }
            if (next == std::string::npos) break;
            pos = next + 1;
        }
        return;
    }
    if (v.type == JsonValue::Type::Object) {
        for (const auto& member : v.object) {
            IniMetaOption option;
            option.value = member.first;
            TextFromJson(member.second, option.label);
            out.push_back(std::move(option));
        }
        return;
    }
    if (v.type == JsonValue::Type::Array) {
        for (const auto& item : v.array) {
            IniMetaOption option;
            if (item.type == JsonValue::Type::Object) {
                if (const auto* value = item.Find("value")) option.value = StringFromJson(*value);
                if (const auto* label = item.Find("label")) TextFromJson(*label, option.label);
            } else if (item.type == JsonValue::Type::String) {
                option.value = item.str;
            }
            if (!option.value.empty()) out.push_back(std::move(option));
        }
    }
}

// 把解析后的键 JSON 填充到 IniMetaKey
// Fill an IniMetaKey from its parsed JSON object
void KeyFromJson(const JsonValue& v, IniMetaKey& key) {
    if (v.type == JsonValue::Type::String) {
        // 裸字符串是帮助文本的简写
        // A bare string is the shorthand for help text
        key.help.SetUntagged(v.str);
        return;
    }
    if (v.type != JsonValue::Type::Object) return;
    if (const auto* p = v.Find("label")) TextFromJson(*p, key.label);
    if (const auto* p = v.Find("unit")) TextFromJson(*p, key.unit);
    if (const auto* p = v.Find("group")) TextFromJson(*p, key.group);
    if (const auto* p = v.Find("tooltip")) TextFromJson(*p, key.tooltip);
    if (const auto* p = v.Find("help")) TextFromJson(*p, key.help);
    if (const auto* p = v.Find("type")) {
        const std::string t = Lower(StringFromJson(*p));
        if (t == "bool") key.type = IniMetaType::Bool;
        else if (t == "int") key.type = IniMetaType::Int;
        else if (t == "float") key.type = IniMetaType::Float;
        else if (t == "enum") key.type = IniMetaType::Enum;
        else if (t == "key") key.type = IniMetaType::Key;
        else if (t == "string") key.type = IniMetaType::String;
    }
    if (const auto* p = v.Find("min")) { key.min = p->number; key.hasMin = true; }
    if (const auto* p = v.Find("max")) { key.max = p->number; key.hasMax = true; }
    if (const auto* p = v.Find("step")) { key.step = p->number; key.hasStep = true; }
    if (const auto* p = v.Find("default")) { key.defaultValue = StringFromJson(*p); key.hasDefault = true; }
    if (const auto* p = v.Find("live")) key.live = ToTriState(*p);
    if (const auto* p = v.Find("advanced")) key.advanced = ToTriState(*p);
    if (const auto* p = v.Find("hidden")) key.hidden = ToTriState(*p);
    if (const auto* p = v.Find("readonly")) key.readonly = ToTriState(*p);
    if (const auto* p = v.Find("custom")) key.custom = ToTriState(*p);
    if (const auto* p = v.Find("modifiers")) key.modifiers = ToTriState(*p);
    if (const auto* p = v.Find("order")) { key.order = static_cast<int>(p->number); key.hasOrder = true; }
    if (const auto* p = v.Find("options")) OptionsFromJson(*p, key.options);
    if (const auto* p = v.Find("true")) { key.trueValue = StringFromJson(*p); key.hasTrueValue = true; }
    if (const auto* p = v.Find("false")) { key.falseValue = StringFromJson(*p); key.hasFalseValue = true; }
    if (const auto* p = v.Find("format")) key.format = Lower(StringFromJson(*p));
    if (const auto* p = v.Find("keys")) {
        key.keys.clear();
        if (p->type == JsonValue::Type::Array)
            for (const auto& item : p->array) {
                const std::string s = StringFromJson(item);
                if (!s.empty()) key.keys.push_back(s);
            }
        else if (p->type == JsonValue::Type::String) {
            std::size_t pos = 0;
            while (pos <= p->str.size()) {
                const auto next = p->str.find(',', pos);
                const std::string part = Trim(p->str.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
                if (!part.empty()) key.keys.push_back(part);
                if (next == std::string::npos) break;
                pos = next + 1;
            }
        }
    }
}

// 把 name=value 应用到指定级别的目标
// Apply one name=value pair to the target at the given level
void ApplyPair(const std::string& rawName, const std::string& value, IniMeta& meta, IniMetaSection* section, IniMetaKey* key, bool modTarget) {
    // 语言标签：label.de 形式，按第一个 '.' 拆分
    // Language tag: the label.de form, split at the first '.'
    std::string name = rawName, lang;
    const auto dot = rawName.find('.');
    if (dot != std::string::npos) { name = rawName.substr(0, dot); lang = Lower(rawName.substr(dot + 1)); }
    const std::string lower = Lower(name);

    auto applyText = [&](LocalizedText& target) {
        if (lang.empty()) target.SetUntagged(value);
        else target.SetForLang(lang, { value });
    };
    auto applyTri = [&](TriState& target) { target = ToTriState(value); };

    if (modTarget) {
        if (lower == "name") applyText(meta.name);
        else if (lower == "description") applyText(meta.description);
        else if (lower == "version") meta.version = value;
        else if (lower == "author") meta.author = value;
        else if (lower == "url") meta.url = value;
        else if (lower == "github") meta.github = value;
        else if (lower == "ini") meta.iniFile = value;
        else if (lower == "live") applyTri(meta.live);
        else if (lower == "comments") applyTri(meta.comments);
        return;
    }
    if (key) {
        if (lower == "label") applyText(key->label);
        else if (lower == "help") applyText(key->help);
        else if (lower == "tooltip") applyText(key->tooltip);
        else if (lower == "unit") applyText(key->unit);
        else if (lower == "group") applyText(key->group);
        else if (lower == "type") {
            const std::string t = Lower(value);
            if (t == "bool") key->type = IniMetaType::Bool;
            else if (t == "int") key->type = IniMetaType::Int;
            else if (t == "float") key->type = IniMetaType::Float;
            else if (t == "enum") key->type = IniMetaType::Enum;
            else if (t == "key") key->type = IniMetaType::Key;
            else if (t == "string") key->type = IniMetaType::String;
        }
        else if (lower == "min") { key->min = std::strtod(value.c_str(), nullptr); key->hasMin = true; }
        else if (lower == "max") { key->max = std::strtod(value.c_str(), nullptr); key->hasMax = true; }
        else if (lower == "step") { key->step = std::strtod(value.c_str(), nullptr); key->hasStep = true; }
        else if (lower == "default") { key->defaultValue = value; key->hasDefault = true; }
        else if (lower == "live") applyTri(key->live);
        else if (lower == "restart") key->live = TriState::False;
        else if (lower == "advanced") applyTri(key->advanced);
        else if (lower == "hidden") applyTri(key->hidden);
        else if (lower == "readonly") applyTri(key->readonly);
        else if (lower == "custom") applyTri(key->custom);
        else if (lower == "modifiers") applyTri(key->modifiers);
        else if (lower == "order") { key->order = std::atoi(value.c_str()); key->hasOrder = true; }
        else if (lower == "true") { key->trueValue = value; key->hasTrueValue = true; }
        else if (lower == "false") { key->falseValue = value; key->hasFalseValue = true; }
        else if (lower == "format") key->format = Lower(value);
        else if (lower == "options") {
            JsonValue v;
            v.type = JsonValue::Type::String;
            v.str = value;
            OptionsFromJson(v, key->options);
        }
        else if (lower == "keys") {
            key->keys.clear();
            std::size_t pos = 0;
            while (pos <= value.size()) {
                const auto next = value.find(',', pos);
                const std::string part = Trim(value.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
                if (!part.empty()) key->keys.push_back(part);
                if (next == std::string::npos) break;
                pos = next + 1;
            }
        }
        return;
    }
    if (section) {
        if (lower == "label") applyText(section->label);
        else if (lower == "description") applyText(section->description);
        else if (lower == "hidden") applyTri(section->hidden);
        else if (lower == "advanced") applyTri(section->advanced);
        else if (lower == "order") { section->order = std::atoi(value.c_str()); section->hasOrder = true; }
        return;
    }
    // 无上下文时按 mod 级处理
    // With no context, treat as mod level
    if (lower == "name") applyText(meta.name);
    else if (lower == "description") applyText(meta.description);
    else if (lower == "version") meta.version = value;
    else if (lower == "author") meta.author = value;
    else if (lower == "url") meta.url = value;
    else if (lower == "live") applyTri(meta.live);
    else if (lower == "comments") applyTri(meta.comments);
}

// 把裸单词（标志）应用到指定级别的目标
// Apply a bare word (flag) to the target at the given level
void ApplyFlag(const std::string& word, IniMeta& meta, IniMetaSection* section, IniMetaKey* key, bool modTarget) {
    const std::string lower = Lower(word);
    if (modTarget) {
        if (lower == "live") meta.live = TriState::True;
        return;
    }
    if (key) {
        if (lower == "advanced") key->advanced = TriState::True;
        else if (lower == "hidden") key->hidden = TriState::True;
        else if (lower == "readonly") key->readonly = TriState::True;
        else if (lower == "live") key->live = TriState::True;
        else if (lower == "restart") key->live = TriState::False;
        else if (lower == "custom") key->custom = TriState::True;
        else if (lower == "bool") key->type = IniMetaType::Bool;
        else if (lower == "int") key->type = IniMetaType::Int;
        else if (lower == "float") key->type = IniMetaType::Float;
        else if (lower == "enum") key->type = IniMetaType::Enum;
        else if (lower == "key") key->type = IniMetaType::Key;
        else if (lower == "string") key->type = IniMetaType::String;
        return;
    }
    if (section) {
        if (lower == "hidden") section->hidden = TriState::True;
        else if (lower == "advanced") section->advanced = TriState::True;
    }
}

// 判断某位置起是否是 name= 记号（name 由字母/数字/._- 组成）
// Whether a name= token (letters/digits/._-) starts at the given position
bool IsNameEqualsAt(const std::string& text, std::size_t pos) {
    if (pos >= text.size()) return false;
    const char c = text[pos];
    if (!(std::isalpha(static_cast<unsigned char>(c)) || c == '_')) return false;
    std::size_t i = pos + 1;
    while (i < text.size()) {
        const char d = text[i];
        if (std::isalnum(static_cast<unsigned char>(d)) || d == '.' || d == '_' || d == '-') ++i;
        else break;
    }
    return i < text.size() && text[i] == '=';
}

} // namespace

void LocalizedText::SetForLang(const std::string& tag, std::vector<std::string> lines) {
    const std::string lower = Lower(tag);
    for (auto& entry : byLang) {
        if (entry.first == lower) { entry.second = std::move(lines); return; }
    }
    byLang.emplace_back(lower, std::move(lines));
}

std::string MapCmmLanguage(const std::string& cmmLang) {
    const std::string lower = Lower(cmmLang);
    if (lower == "eng") return "en";
    if (lower == "zho-cn") return "zh-cn";
    if (lower == "zho-tw") return "zh-tw";
    if (lower == "kor") return "ko";
    if (lower == "jpn") return "ja";
    if (lower == "ger") return "de";
    if (lower == "fre") return "fr";
    if (lower == "spa-es") return "es-es";
    if (lower == "spa-mx") return "es-mx";
    if (lower == "por-br") return "pt-br";
    if (lower == "rus") return "ru";
    if (lower == "ita") return "it";
    if (lower == "pol") return "pl";
    if (lower == "tur") return "tr";
    if (lower == "ara") return "ar";
    return lower;
}

std::vector<std::string> LocalizedText::Resolve(const std::string& cmmLang) const {
    const std::string tag = MapCmmLanguage(cmmLang);
    const auto find = [&](const std::string& want) -> const std::vector<std::string>* {
        for (const auto& entry : byLang)
            if (entry.first == want) return &entry.second;
        return nullptr;
    };
    // 精确标签
    // Exact tag
    if (const auto* lines = find(tag)) return *lines;
    // 基础语言
    // Base language
    const auto dash = tag.find('-');
    if (dash != std::string::npos)
        if (const auto* lines = find(tag.substr(0, dash))) return *lines;
    // 无标签文本
    // Untagged text
    if (!untagged.empty()) return untagged;
    // 英语
    // English
    if (const auto* lines = find("en")) return *lines;
    // 首个可用语言
    // First available language
    if (!byLang.empty()) return byLang.front().second;
    return {};
}

std::string LocalizedText::ResolveLine(const std::string& cmmLang) const {
    const auto lines = Resolve(cmmLang);
    std::string out;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        if (i) out += '\n';
        out += lines[i];
    }
    return out;
}

IniMetaKey* IniMetaSection::FindKey(const std::string& name) {
    for (auto& entry : keys) if (entry.first == name) return &entry.second;
    return nullptr;
}
const IniMetaKey* IniMetaSection::FindKey(const std::string& name) const {
    for (const auto& entry : keys) if (entry.first == name) return &entry.second;
    return nullptr;
}
IniMetaKey& IniMetaSection::EnsureKey(const std::string& name) {
    if (auto* found = FindKey(name)) return *found;
    keys.emplace_back(name, IniMetaKey{});
    return keys.back().second;
}

IniMetaSection* IniMeta::FindSection(const std::string& name) {
    for (auto& entry : sections) if (entry.first == name) return &entry.second;
    return nullptr;
}
const IniMetaSection* IniMeta::FindSection(const std::string& name) const {
    for (const auto& entry : sections) if (entry.first == name) return &entry.second;
    return nullptr;
}
IniMetaSection& IniMeta::EnsureSection(const std::string& name) {
    if (auto* found = FindSection(name)) return *found;
    sections.emplace_back(name, IniMetaSection{});
    return sections.back().second;
}

void IniMeta::MergeFrom(const IniMeta& other) {
    // 逐字段合并：other 中“已指定”的字段覆盖本对象
    // Field-wise merge: fields specified in other override this object
    if (!other.name.Empty()) name = other.name;
    if (!other.description.Empty()) description = other.description;
    if (!other.version.empty()) version = other.version;
    if (!other.author.empty()) author = other.author;
    if (!other.url.empty()) url = other.url;
    if (!other.github.empty()) github = other.github;
    if (!other.iniFile.empty()) iniFile = other.iniFile;
    if (other.live != TriState::Unset) live = other.live;
    if (other.comments != TriState::Unset) comments = other.comments;
    for (const auto& secEntry : other.sections) {
        auto& target = EnsureSection(secEntry.first);
        const auto& src = secEntry.second;
        if (!src.label.Empty()) target.label = src.label;
        if (!src.description.Empty()) target.description = src.description;
        if (src.hidden != TriState::Unset) target.hidden = src.hidden;
        if (src.advanced != TriState::Unset) target.advanced = src.advanced;
        if (src.hasOrder) { target.order = src.order; target.hasOrder = true; }
        for (const auto& keyEntry : src.keys) {
            auto& keyTarget = target.EnsureKey(keyEntry.first);
            const auto& k = keyEntry.second;
            if (!k.label.Empty()) keyTarget.label = k.label;
            if (!k.unit.Empty()) keyTarget.unit = k.unit;
            if (!k.group.Empty()) keyTarget.group = k.group;
            if (!k.tooltip.Empty()) keyTarget.tooltip = k.tooltip;
            if (!k.help.Empty()) keyTarget.help = k.help;
            if (k.type != IniMetaType::Unknown) keyTarget.type = k.type;
            if (k.hasMin) { keyTarget.min = k.min; keyTarget.hasMin = true; }
            if (k.hasMax) { keyTarget.max = k.max; keyTarget.hasMax = true; }
            if (k.hasStep) { keyTarget.step = k.step; keyTarget.hasStep = true; }
            if (k.hasDefault) { keyTarget.defaultValue = k.defaultValue; keyTarget.hasDefault = true; }
            if (k.live != TriState::Unset) keyTarget.live = k.live;
            if (k.advanced != TriState::Unset) keyTarget.advanced = k.advanced;
            if (k.hidden != TriState::Unset) keyTarget.hidden = k.hidden;
            if (k.readonly != TriState::Unset) keyTarget.readonly = k.readonly;
            if (k.custom != TriState::Unset) keyTarget.custom = k.custom;
            if (k.modifiers != TriState::Unset) keyTarget.modifiers = k.modifiers;
            if (k.hasOrder) { keyTarget.order = k.order; keyTarget.hasOrder = true; }
            if (!k.options.empty()) keyTarget.options = k.options;
            if (k.hasTrueValue) { keyTarget.trueValue = k.trueValue; keyTarget.hasTrueValue = true; }
            if (k.hasFalseValue) { keyTarget.falseValue = k.falseValue; keyTarget.hasFalseValue = true; }
            if (!k.format.empty()) keyTarget.format = k.format;
            if (!k.keys.empty()) keyTarget.keys = k.keys;
        }
    }
}

bool ParseIniMetaJson(const std::string& text, IniMeta& out) {
    JsonValue root;
    if (!ParseJson(text, root) || root.type != JsonValue::Type::Object) return false;
    if (const auto* p = root.Find("name")) TextFromJson(*p, out.name);
    if (const auto* p = root.Find("description")) TextFromJson(*p, out.description);
    if (const auto* p = root.Find("version")) out.version = StringFromJson(*p);
    if (const auto* p = root.Find("author")) out.author = StringFromJson(*p);
    if (const auto* p = root.Find("url")) out.url = StringFromJson(*p);
    if (const auto* p = root.Find("github")) out.github = StringFromJson(*p);
    if (const auto* p = root.Find("ini")) out.iniFile = StringFromJson(*p);
    if (const auto* p = root.Find("live")) out.live = ToTriState(*p);
    if (const auto* p = root.Find("comments")) out.comments = ToTriState(*p);
    if (const auto* sections = root.Find("sections")) {
        if (sections->type == JsonValue::Type::Object) {
            for (const auto& secEntry : sections->object) {
                auto& section = out.EnsureSection(secEntry.first);
                const auto& sv = secEntry.second;
                if (sv.type != JsonValue::Type::Object) continue;
                if (const auto* p = sv.Find("label")) TextFromJson(*p, section.label);
                if (const auto* p = sv.Find("description")) TextFromJson(*p, section.description);
                if (const auto* p = sv.Find("hidden")) section.hidden = ToTriState(*p);
                if (const auto* p = sv.Find("advanced")) section.advanced = ToTriState(*p);
                if (const auto* p = sv.Find("order")) { section.order = static_cast<int>(p->number); section.hasOrder = true; }
                if (const auto* keys = sv.Find("keys")) {
                    if (keys->type == JsonValue::Type::Object) {
                        for (const auto& keyEntry : keys->object) {
                            auto& key = section.EnsureKey(keyEntry.first);
                            KeyFromJson(keyEntry.second, key);
                        }
                    }
                }
            }
        }
    }
    return true;
}

void ApplyDirectiveLine(const std::string& line, IniMeta& meta, IniMetaSection* section, IniMetaKey* key) {
    // 去掉前导空白与 ;@ 或 #@ 前缀
    // Strip leading whitespace and the ;@ or #@ prefix
    std::string content = Trim(line);
    if (content.size() < 2 || (content[0] != ';' && content[0] != '#') || content[1] != '@') return;
    content = Trim(content.substr(2));
    bool modTarget = false;
    if (content.size() > 3 && Lower(content.substr(0, 3)) == "mod" && std::isspace(static_cast<unsigned char>(content[3]))) {
        modTarget = true;
        content = Trim(content.substr(3));
    }
    std::size_t pos = 0;
    while (pos < content.size()) {
        while (pos < content.size() && std::isspace(static_cast<unsigned char>(content[pos]))) ++pos;
        if (pos >= content.size()) break;
        if (IsNameEqualsAt(content, pos)) {
            // 读取 name=
            // Read the name=
            const std::size_t nameStart = pos;
            while (pos < content.size() && content[pos] != '=') ++pos;
            const std::string name = content.substr(nameStart, pos - nameStart);
            ++pos; // 跳过 '='
            std::string value;
            if (pos < content.size() && content[pos] == '"') {
                // 引号值：读到下一个引号
                // Quoted value: read to the next quote
                ++pos;
                const auto close = content.find('"', pos);
                if (close == std::string::npos) { value = content.substr(pos); pos = content.size(); }
                else { value = content.substr(pos, close - pos); pos = close + 1; }
            } else {
                // 无引号值：跑到下一个 name= 记号或行尾
                // Unquoted value: runs to the next name= token or the end of the line
                std::size_t end = content.size();
                for (std::size_t i = pos; i < content.size(); ++i) {
                    if (content[i] == ' ' || content[i] == '\t') {
                        std::size_t next = i + 1;
                        while (next < content.size() && (content[next] == ' ' || content[next] == '\t')) ++next;
                        if (IsNameEqualsAt(content, next)) { end = i; break; }
                    }
                }
                value = Trim(content.substr(pos, end - pos));
                pos = end;
            }
            ApplyPair(name, value, meta, section, key, modTarget);
        } else {
            // 裸单词标志
            // Bare word flag
            const std::size_t start = pos;
            while (pos < content.size() && !std::isspace(static_cast<unsigned char>(content[pos]))) ++pos;
            ApplyFlag(content.substr(start, pos - start), meta, section, key, modTarget);
        }
    }
}

bool ParseIniMetaAnnotatedIni(const std::string& text, IniMeta& out) {
    IniDocument doc;
    if (!doc.LoadFromBytes(text)) return false;
    const IniAnalysis analysis = AnalyzeIni(doc);
    out = analysis.meta;
    // 带注释的默认 ini：其中每个值即对应键的默认值
    // Annotated default ini: every value acts as the default of its key
    for (const auto& keyInfo : analysis.keys) {
        auto& key = out.EnsureSection(keyInfo.section).EnsureKey(keyInfo.key);
        key.defaultValue = keyInfo.value;
        key.hasDefault = true;
    }
    return true;
}

std::vector<std::string> ReadEmbeddedMetaTexts(const std::wstring& asiPath) {
    std::vector<std::string> out;
    // 第一路：INIMETA 类型资源；以纯数据方式映射模块，绝不执行插件代码
    // First source: INIMETA-type resources; the module is mapped as pure data, plugin code is never executed
    HMODULE module = LoadLibraryExW(asiPath.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
    if (module) {
        struct Context { HMODULE module; std::vector<std::string>* out; } context{ module, &out };
        auto enumLangProc = [](HMODULE m, LPCWSTR t, LPCWSTR n, WORD lang, LONG_PTR p) -> BOOL {
            auto* c = reinterpret_cast<Context*>(p);
            HRSRC res = FindResourceExW(m, t, n, lang);
            if (!res) return TRUE;
            const DWORD size = SizeofResource(m, res);
            HGLOBAL handle = LoadResource(m, res);
            if (!handle || size == 0 || size > 16u * 1024u * 1024u) return TRUE;
            const auto* data = static_cast<const char*>(LockResource(handle));
            if (data) c->out->emplace_back(data, size);
            return TRUE;
        };
        struct NameContext {
            std::vector<std::string>* out;
            BOOL (CALLBACK* langProc)(HMODULE, LPCWSTR, LPCWSTR, WORD, LONG_PTR);
        } nameCtx{ &out, enumLangProc };
        EnumResourceNamesW(module, L"INIMETA", [](HMODULE mod, LPCWSTR type, LPWSTR name, LONG_PTR param) -> BOOL {
            auto* nc = reinterpret_cast<NameContext*>(param);
            if (IS_INTRESOURCE(name)) return TRUE;
            Context ctx{ mod, nc->out };
            EnumResourceLanguagesW(mod, type, name, nc->langProc, reinterpret_cast<LONG_PTR>(&ctx));
            return TRUE;
        }, reinterpret_cast<LONG_PTR>(&nameCtx));
        FreeLibrary(module);
    }
    // 第二路：文件字节中的 @@INIMETA@@ ... @@/INIMETA@@ 标记
    // Second source: @@INIMETA@@ ... @@/INIMETA@@ markers in the file bytes
    HANDLE file = CreateFileW(asiPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        std::string bytes;
        for (;;) {
            char buffer[65536];
            DWORD read = 0;
            if (!ReadFile(file, buffer, sizeof(buffer), &read, nullptr) || read == 0) break;
            bytes.append(buffer, read);
            if (bytes.size() > 64u * 1024u * 1024u) break;
        }
        CloseHandle(file);
        static const std::string kOpen = "@@INIMETA@@";
        static const std::string kClose = "@@/INIMETA@@";
        std::size_t pos = 0;
        while ((pos = bytes.find(kOpen, pos)) != std::string::npos) {
            const std::size_t begin = pos + kOpen.size();
            const auto end = bytes.find(kClose, begin);
            if (end == std::string::npos) break;
            out.push_back(bytes.substr(begin, end - begin));
            pos = end + kClose.size();
        }
    }
    return out;
}

} // namespace cmm::ini_bridge
