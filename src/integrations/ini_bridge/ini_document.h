#pragma once

// 文件用途：INI 桥接的高保真 INI 文档（解析与写回保留注释、空行、键序、间距、行尾与编码）
// File purpose: high-fidelity INI document for the INI bridge (parse and write-back preserve comments, blank lines, key order, spacing, line endings and encoding)

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace cmm::ini_bridge {

// INI 文档的行种类
// INI document line kinds
enum class IniLineKind : std::uint8_t {
    Blank,
    Comment,
    Section,
    KeyValue,
    Other
};

// 单行内容；KeyValue 行额外记录值在行内的字节区间，写回时只替换该区间
// One line; KeyValue lines also record the byte range of the value so write-back replaces only that range
struct IniLine {
    IniLineKind kind = IniLineKind::Other;
    // 解码后的整行内容（不含行尾符）
    // Decoded full line content (without the line ending)
    std::string text;
    // Section 行的段名（不含方括号）
    // Section name for Section lines (without brackets)
    std::string section;
    // KeyValue 行的键与值（已裁剪首尾空白）
    // Key and value for KeyValue lines (trimmed)
    std::string key, value;
    // 值在 text 中的字节区间 [valueBegin, valueEnd)
    // Byte range of the value within text: [valueBegin, valueEnd)
    std::size_t valueBegin = 0, valueEnd = 0;
    // 该行原始行尾符（"\r\n"、"\n" 或空）
    // Original line ending of this line ("\r\n", "\n" or empty)
    std::string ending;
};

// 文件编码；解析与序列化成对使用，保证未修改内容逐字节还原
// File encoding; decode and encode are paired so unmodified content round-trips byte for byte
enum class IniEncoding : std::uint8_t {
    Utf8,
    Utf8Bom,
    Utf16LE,
    Utf16BE,
    Ansi
};

// 高保真 INI 文档：内部统一以 UTF-8 保存行文本，序列化时按原编码输出
// High-fidelity INI document: lines are held as UTF-8 internally and encoded back to the original encoding on serialize
class IniDocument {
public:
    // 从文件读取并解析；失败返回 false
    // Load and parse from a file; returns false on failure
    bool LoadFromFile(const std::wstring& path);
    // 从字节流解析（自动检测编码）
    // Parse from raw bytes (encoding auto-detected)
    bool LoadFromBytes(const std::string& bytes);
    // 序列化回原始编码的字节流；若存在目标编码无法表示的字符则返回 false
    // Serialize back to bytes in the original encoding; returns false if any character cannot be represented
    bool TrySerializeBytes(std::string& outBytes) const;
    // 序列化回原始编码的字节流
    // Serialize back to bytes in the original encoding
    std::string SerializeBytes() const;
    // 原子写回文件（同目录临时文件 + 替换），失败返回 false
    // Atomic write-back (temp file in the same directory + replace); returns false on failure
    bool SaveToFile(const std::wstring& path) const;

    // 查询键值；section 传空串表示文件顶部的无名段
    // Query a value; pass an empty section for the unnamed top section
    bool GetValue(const std::string& section, const std::string& key, std::string& out) const;
    // 设置键值；只替换值区间，键不存在时追加到段末尾
    // Set a value; only the value range is replaced, missing keys are appended at the end of the section
    void SetValue(const std::string& section, const std::string& key, const std::string& value);

    const std::vector<IniLine>& Lines() const { return m_lines; }
    // 文件主导行尾符，新增行使用它
    // Dominant line ending of the file, used for newly added lines
    const std::string& DefaultEnding() const { return m_defaultEnding; }
    IniEncoding Encoding() const { return m_encoding; }

private:
    std::vector<IniLine> m_lines;
    std::string m_defaultEnding = "\r\n";
    IniEncoding m_encoding = IniEncoding::Utf8;
};

} // namespace cmm::ini_bridge
