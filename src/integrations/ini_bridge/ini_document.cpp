// INI 桥接的高保真 INI 文档实现：编码检测、行分类、值区间替换与原子写回
// High-fidelity INI document implementation for the INI bridge: encoding detection, line classification, value-range replacement and atomic write-back
#include "ini_document.h"

#include <windows.h>

#include <algorithm>
#include <cstring>

namespace cmm::ini_bridge {
namespace {

// 裁剪首尾空白（空格与制表符）
// Trim leading and trailing whitespace (spaces and tabs)
std::string Trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t");
    return s.substr(first, last - first + 1);
}

// 判断字节流是否为合法 UTF-8
// Whether the byte stream is well-formed UTF-8
bool IsValidUtf8(const std::string& s) {
    const auto* p = reinterpret_cast<const unsigned char*>(s.data());
    std::size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = p[i];
        if (c < 0x80) { ++i; continue; }
        int extra = 0;
        if ((c & 0xE0) == 0xC0) extra = 1;
        else if ((c & 0xF0) == 0xE0) extra = 2;
        else if ((c & 0xF8) == 0xF0) extra = 3;
        else return false;
        if (i + static_cast<std::size_t>(extra) >= s.size()) return false;
        for (int k = 1; k <= extra; ++k)
            if ((p[i + k] & 0xC0) != 0x80) return false;
        i += static_cast<std::size_t>(extra) + 1;
    }
    return true;
}

// 检测编码：BOM 优先，其次 UTF-16 无 BOM 的 NUL 分布启发，再是 UTF-8 校验，最后回退 ANSI
// Detect encoding: BOM first, then NUL-distribution heuristic for BOM-less UTF-16, then UTF-8 validation, ANSI last
IniEncoding DetectEncoding(const std::string& bytes, std::size_t& bomSize) {
    bomSize = 0;
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bomSize = 3;
        return IniEncoding::Utf8Bom;
    }
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) {
        bomSize = 2;
        return IniEncoding::Utf16LE;
    }
    if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF) {
        bomSize = 2;
        return IniEncoding::Utf16BE;
    }
    // 无 BOM 的 UTF-16 임 heuristic：统计奇偶位置 NUL 字节数量
    // BOM-less UTF-16 heuristic: count NUL bytes at even and odd positions
    std::size_t evenNul = 0, oddNul = 0, pairs = bytes.size() / 2;
    for (std::size_t i = 0; i + 1 < bytes.size(); i += 2) {
        if (bytes[i] == '\0') ++evenNul;
        if (bytes[i + 1] == '\0') ++oddNul;
    }
    if (pairs > 8 && oddNul * 4 > pairs * 3 && evenNul * 4 < pairs) return IniEncoding::Utf16LE;
    if (pairs > 8 && evenNul * 4 > pairs * 3 && oddNul * 4 < pairs) return IniEncoding::Utf16BE;
    if (IsValidUtf8(bytes)) return IniEncoding::Utf8;
    return IniEncoding::Ansi;
}

// 把任意编码字节流解码为 UTF-8 字符串
// Decode a byte stream in any supported encoding to a UTF-8 string
std::string DecodeToUtf8(const std::string& bytes, IniEncoding encoding, std::size_t bomSize) {
    const char* data = bytes.data() + bomSize;
    const std::size_t size = bytes.size() - bomSize;
    if (encoding == IniEncoding::Utf8 || encoding == IniEncoding::Utf8Bom)
        return std::string(data, size);
    std::wstring wide;
    if (encoding == IniEncoding::Utf16LE || encoding == IniEncoding::Utf16BE) {
        wide.resize(size / 2);
        for (std::size_t i = 0; i + 1 < size; i += 2) {
            const auto lo = static_cast<unsigned char>(data[i]);
            const auto hi = static_cast<unsigned char>(data[i + 1]);
            wide[i / 2] = encoding == IniEncoding::Utf16LE
                ? static_cast<wchar_t>(lo | (hi << 8))
                : static_cast<wchar_t>(hi | (lo << 8));
        }
    } else {
        const int n = MultiByteToWideChar(CP_ACP, 0, data, static_cast<int>(size), nullptr, 0);
        if (n <= 0) return {};
        wide.resize(static_cast<std::size_t>(n));
        MultiByteToWideChar(CP_ACP, 0, data, static_cast<int>(size), wide.data(), n);
    }
    const int n = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// 把 UTF-8 字符串编码回目标编码字节流（含 BOM）；若编码无法表示某些字符则返回 false
// Encode a UTF-8 string back to the target encoding byte stream (including BOM); returns false on unrepresentable characters
bool EncodeFromUtf8(const std::string& utf8, IniEncoding encoding, std::string& outBytes) {
    outBytes.clear();
    std::string body;
    if (encoding == IniEncoding::Utf8 || encoding == IniEncoding::Utf8Bom) {
        body = utf8;
    } else if (!utf8.empty()) {
        const int wn = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
        if (wn <= 0) return false;
        std::wstring wide(static_cast<std::size_t>(wn), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), wide.data(), wn);
        if (encoding == IniEncoding::Utf16LE || encoding == IniEncoding::Utf16BE) {
            body.resize(wide.size() * 2);
            for (std::size_t i = 0; i < wide.size(); ++i) {
                const auto c = static_cast<std::uint16_t>(wide[i]);
                if (encoding == IniEncoding::Utf16LE) {
                    body[i * 2] = static_cast<char>(c & 0xFF);
                    body[i * 2 + 1] = static_cast<char>(c >> 8);
                } else {
                    body[i * 2] = static_cast<char>(c >> 8);
                    body[i * 2 + 1] = static_cast<char>(c & 0xFF);
                }
            }
        } else {
            BOOL usedDefault = FALSE;
            const int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()),
                                              nullptr, 0, nullptr, &usedDefault);
            if (n <= 0 || usedDefault) return false;
            body.resize(static_cast<std::size_t>(n));
            WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, wide.data(), static_cast<int>(wide.size()),
                                body.data(), n, nullptr, &usedDefault);
            if (usedDefault) return false;
        }
    }
    if (encoding == IniEncoding::Utf8Bom) outBytes = "\xEF\xBB\xBF";
    else if (encoding == IniEncoding::Utf16LE) outBytes = "\xFF\xFE";
    else if (encoding == IniEncoding::Utf16BE) outBytes = "\xFE\xFF";
    outBytes += body;
    return true;
}

// 对单行文本做分类并填充 IniLine 字段
// Classify one line of text and fill the IniLine fields
void ClassifyLine(IniLine& line) {
    const std::string trimmed = Trim(line.text);
    if (trimmed.empty()) { line.kind = IniLineKind::Blank; return; }
    if (trimmed[0] == ';' || trimmed[0] == '#') { line.kind = IniLineKind::Comment; return; }
    if (trimmed.front() == '[') {
        const auto close = trimmed.find(']');
        if (close != std::string::npos) {
            line.kind = IniLineKind::Section;
            line.section = trimmed.substr(1, close - 1);
            return;
        }
    }
    const auto eq = line.text.find('=');
    if (eq != std::string::npos) {
        line.kind = IniLineKind::KeyValue;
        line.key = Trim(line.text.substr(0, eq));
        std::size_t begin = eq + 1;
        while (begin < line.text.size() && (line.text[begin] == ' ' || line.text[begin] == '\t')) ++begin;
        std::size_t end = line.text.size();
        while (end > begin && (line.text[end - 1] == ' ' || line.text[end - 1] == '\t')) --end;
        line.valueBegin = begin;
        line.valueEnd = end;
        line.value = line.text.substr(begin, end - begin);
        return;
    }
    line.kind = IniLineKind::Other;
}

} // namespace

bool IniDocument::LoadFromFile(const std::wstring& path) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    std::string bytes;
    for (;;) {
        char buffer[65536];
        DWORD read = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &read, nullptr)) { CloseHandle(file); return false; }
        if (read == 0) break;
        bytes.append(buffer, read);
        if (bytes.size() > 64u * 1024u * 1024u) { CloseHandle(file); return false; }
    }
    CloseHandle(file);
    return LoadFromBytes(bytes);
}

bool IniDocument::LoadFromBytes(const std::string& bytes) {
    m_lines.clear();
    std::size_t bomSize = 0;
    m_encoding = DetectEncoding(bytes, bomSize);
    const std::string text = DecodeToUtf8(bytes, m_encoding, bomSize);
    // 统计行尾以确定主导行尾符
    // Count line endings to determine the dominant one
    std::size_t crlf = 0, lf = 0;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] != '\n') continue;
        if (i > 0 && text[i - 1] == '\r') ++crlf; else ++lf;
    }
    m_defaultEnding = (lf > crlf) ? "\n" : "\r\n";
    std::size_t pos = 0;
    while (pos < text.size()) {
        const auto nl = text.find('\n', pos);
        IniLine line;
        if (nl == std::string::npos) {
            line.text = text.substr(pos);
            line.ending = "";
            pos = text.size();
        } else {
            const bool cr = nl > pos && text[nl - 1] == '\r';
            line.text = text.substr(pos, nl - pos - (cr ? 1 : 0));
            line.ending = cr ? "\r\n" : "\n";
            pos = nl + 1;
        }
        ClassifyLine(line);
        m_lines.push_back(std::move(line));
    }
    return true;
}

bool IniDocument::TrySerializeBytes(std::string& outBytes) const {
    std::string utf8;
    for (const auto& line : m_lines) {
        utf8 += line.text;
        utf8 += line.ending;
    }
    return EncodeFromUtf8(utf8, m_encoding, outBytes);
}

std::string IniDocument::SerializeBytes() const {
    std::string out;
    TrySerializeBytes(out);
    return out;
}

bool IniDocument::SaveToFile(const std::wstring& path) const {
    std::string bytes;
    if (!TrySerializeBytes(bytes)) return false;
    // 首次保存时备份旧文件（若 .bak 尚不存在）
    // Back up the original file on the first save (when .bak does not exist yet)
    const std::wstring backupPath = path + L".bak";
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(backupPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
        CopyFileW(path.c_str(), backupPath.c_str(), TRUE);
    }
    // 同目录临时文件 + 原子替换，保证读到的要么是旧文件要么是新文件
    // Temp file in the same directory + atomic replace, so readers see either the old or the new file
    std::wstring temp = path + L".cmmtmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const BOOL ok = WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr);
    CloseHandle(file);
    if (!ok || written != bytes.size()) { DeleteFileW(temp.c_str()); return false; }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

bool IniDocument::GetValue(const std::string& section, const std::string& key, std::string& out) const {
    std::string current;
    for (const auto& line : m_lines) {
        if (line.kind == IniLineKind::Section) { current = line.section; continue; }
        if (line.kind != IniLineKind::KeyValue) continue;
        if (current == section && line.key == key) { out = line.value; return true; }
    }
    return false;
}

void IniDocument::SetValue(const std::string& section, const std::string& key, const std::string& value) {
    // 第一遍：按当前段名匹配键；同时记录目标段的插入位置
    // First pass: match the key by current section name; also record the insertion point of the target section
    std::string current;
    bool inTarget = section.empty();
    std::size_t insertAt = 0;
    bool seenTarget = section.empty();
    for (std::size_t i = 0; i < m_lines.size(); ++i) {
        auto& line = m_lines[i];
        if (line.kind == IniLineKind::Section) {
            if (inTarget) { insertAt = i; inTarget = false; }
            current = line.section;
            if (current == section) { inTarget = true; seenTarget = true; }
            continue;
        }
        if (line.kind != IniLineKind::KeyValue) continue;
        if (current == section && line.key == key) {
            // 只替换值区间，保留等号、间距与尾随空白
            // Replace only the value range, preserving the equals sign, spacing and trailing whitespace
            line.text.replace(line.valueBegin, line.valueEnd - line.valueBegin, value);
            line.value = value;
            line.valueEnd = line.valueBegin + value.size();
            return;
        }
        if (inTarget && current == section) insertAt = i + 1;
    }
    if (inTarget || (!seenTarget && !section.empty())) insertAt = m_lines.size();
    if (insertAt > 0 && m_lines[insertAt - 1].ending.empty())
        m_lines[insertAt - 1].ending = m_defaultEnding;
    // 键不存在：追加到段末尾；段本身也不存在时先追加段标题
    // Key missing: append at the end of the section; when the section is missing too, append its header first
    if (!seenTarget && !section.empty()) {
        IniLine header;
        header.kind = IniLineKind::Section;
        header.text = "[" + section + "]";
        header.section = section;
        header.ending = m_defaultEnding;
        m_lines.push_back(std::move(header));
        insertAt = m_lines.size();
    }
    IniLine added;
    added.kind = IniLineKind::KeyValue;
    added.key = key;
    added.value = value;
    added.text = key + "=" + value;
    added.valueBegin = key.size() + 1;
    added.valueEnd = added.text.size();
    added.ending = m_defaultEnding;
    m_lines.insert(m_lines.begin() + static_cast<std::ptrdiff_t>(insertAt), std::move(added));
}

} // namespace cmm::ini_bridge
