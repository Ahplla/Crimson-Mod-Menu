#pragma once

// 文件用途：INI Bridge 的 inimeta 元数据结构、多语言文本、JSON/指令/内嵌解析与逐字段合并
// File purpose: inimeta metadata structures, localized text, JSON/directive/embedded parsing and field-wise merge for the INI bridge

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ini_document.h"

namespace cmm::ini_bridge {

// 多语言文本：无标签文本行 + 按语言标签键控的文本行
// Localized text: untagged lines plus lines keyed by language tag
struct LocalizedText {
    std::vector<std::string> untagged;
    std::vector<std::pair<std::string, std::vector<std::string>>> byLang;

    bool Empty() const { return untagged.empty() && byLang.empty(); }
    void Clear() { untagged.clear(); byLang.clear(); }
    // 设置无标签文本（单行）
    // Set the untagged text (single line)
    void SetUntagged(const std::string& line) { untagged.assign(1, line); byLang.clear(); }
    // 按语言标签设置文本行
    // Set lines for a language tag
    void SetForLang(const std::string& tag, std::vector<std::string> lines);
    // 按 CMM 语言代码解析：精确标签 -> 基础语言 -> 无标签 -> en -> 首个可用
    // Resolve by CMM language code: exact tag -> base language -> untagged -> en -> first available
    std::vector<std::string> Resolve(const std::string& cmmLang) const;
    // 取解析后的单行文本（多行以换行连接）
    // Single-line text after resolution (multiple lines joined with newlines)
    std::string ResolveLine(const std::string& cmmLang) const;
};

// CMM 语言代码（eng、zho-cn…）到 BCP47 标签（en、zh-cn…）的映射
// Mapping from CMM language codes (eng, zho-cn...) to BCP47 tags (en, zh-cn...)
std::string MapCmmLanguage(const std::string& cmmLang);

// 元数据里的三态布尔：未设置 / false / true
// Tri-state boolean in metadata: unset / false / true
enum class TriState : std::uint8_t { Unset, False, True };

// 键的类型声明
// Declared key types
enum class IniMetaType : std::uint8_t { Unknown, Bool, Int, Float, Enum, Key, String };

// 枚举选项：ini 中的值 + 多语言标签
// Enum option: the value as written in the ini plus a localized label
struct IniMetaOption {
    std::string value;
    LocalizedText label;
};

// 单个键的元数据；所有字段可选
// Metadata of one key; every field is optional
struct IniMetaKey {
    LocalizedText label, unit, group, tooltip, help;
    IniMetaType type = IniMetaType::Unknown;
    bool hasMin = false, hasMax = false, hasStep = false;
    double min = 0.0, max = 0.0, step = 0.0;
    bool hasDefault = false;
    std::string defaultValue;
    TriState live = TriState::Unset;
    TriState advanced = TriState::Unset;
    TriState hidden = TriState::Unset;
    TriState readonly = TriState::Unset;
    TriState custom = TriState::Unset;
    bool hasOrder = false;
    int order = 0;
    std::vector<IniMetaOption> options;
    std::string trueValue = "1", falseValue = "0";
    bool hasTrueValue = false, hasFalseValue = false;
    // 键位格式：vk（十进制虚拟键码）、hex（0x2D）、name（Ctrl+F1）
    // Key format: vk (decimal virtual-key code), hex (0x2D), name (Ctrl+F1)
    std::string format;
    // 模组声明读取的按键列表（原样保存）
    // Key list the mod declares it reads (kept verbatim)
    std::vector<std::string> keys;
    TriState modifiers = TriState::Unset;
};

// 段的元数据
// Metadata of one section
struct IniMetaSection {
    LocalizedText label, description;
    TriState hidden = TriState::Unset;
    TriState advanced = TriState::Unset;
    bool hasOrder = false;
    int order = 0;
    // 键按声明顺序保存
    // Keys kept in declaration order
    std::vector<std::pair<std::string, IniMetaKey>> keys;

    IniMetaKey* FindKey(const std::string& name);
    const IniMetaKey* FindKey(const std::string& name) const;
    IniMetaKey& EnsureKey(const std::string& name);
};

// 整份 mod 的元数据
// Metadata of a whole mod
struct IniMeta {
    LocalizedText name, description;
    std::string version, author, url, github;
    // 本元数据描述的 ini文件名（空表示与插件同名）
    // Name of the ini file this metadata describes (empty means same name as the plugin)
    std::string iniFile;
    TriState live = TriState::Unset;
    TriState comments = TriState::Unset;
    // 段按声明顺序保存
    // Sections kept in declaration order
    std::vector<std::pair<std::string, IniMetaSection>> sections;

    IniMetaSection* FindSection(const std::string& name);
    const IniMetaSection* FindSection(const std::string& name) const;
    IniMetaSection& EnsureSection(const std::string& name);
    // 逐字段合并：other 中已指定的字段覆盖本对象
    // Field-wise merge: fields specified in other override this object
    void MergeFrom(const IniMeta& other);
};

// 从 JSON 文本解析 inimeta；失败返回 false
// Parse inimeta from JSON text; returns false on failure
bool ParseIniMetaJson(const std::string& text, IniMeta& out);

// 解析一行 ;@（或 #@）指令；mod/section/key 按上下文传入，空指针表示该级不可用
// Parse one ;@ (or #@) directive line; mod/section/key come from context, nullptr means that level is unavailable
void ApplyDirectiveLine(const std::string& line, IniMeta& meta, IniMetaSection* section, IniMetaKey* key);

// 从“带注释的默认 ini”形态解析 inimeta（其中每个值即对应键的默认值）
// Parse inimeta from the annotated-default-ini form (every value acts as the key's default)
bool ParseIniMetaAnnotatedIni(const std::string& text, IniMeta& out);

// 读取 .asi 内嵌的元数据文本：INIMETA 类型资源与 @@INIMETA@@ 标记，均以只读数据方式映射，绝不执行插件代码
// Read embedded metadata texts from an .asi: INIMETA-type resources and @@INIMETA@@ markers, mapped as read-only data, plugin code is never executed
std::vector<std::string> ReadEmbeddedMetaTexts(const std::wstring& asiPath);

} // namespace cmm::ini_bridge
