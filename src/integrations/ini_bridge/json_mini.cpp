// INI 桥接自用的最小 JSON 解析器实现：递归下降，允许注释与尾逗号，带深度与尺寸上限
// Minimal JSON parser implementation for the INI bridge: recursive descent, comments and trailing commas allowed, depth and size caps
#include "json_mini.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>

namespace cmm::ini_bridge {
namespace {

constexpr std::size_t kMaxDepth = 100;
constexpr std::size_t kMaxInputBytes = 16u * 1024u * 1024u;

struct Parser {
    const std::string& text;
    std::size_t pos = 0;
    bool failed = false;

    explicit Parser(const std::string& input) : text(input) {}

    // 跳过空白与注释
    // Skip whitespace and comments
    void SkipTrivia() {
        for (;;) {
            while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '\r' || text[pos] == '\n')) ++pos;
            if (pos + 1 < text.size() && text[pos] == '/' && text[pos + 1] == '/') {
                while (pos < text.size() && text[pos] != '\n') ++pos;
                continue;
            }
            if (pos + 1 < text.size() && text[pos] == '/' && text[pos + 1] == '*') {
                const auto end = text.find("*/", pos + 2);
                if (end == std::string::npos) { failed = true; return; }
                pos = end + 2;
                continue;
            }
            return;
        }
    }

    bool Consume(char c) {
        SkipTrivia();
        if (pos < text.size() && text[pos] == c) { ++pos; return true; }
        return false;
    }

    // 解析字符串（含转义与 \uXXX 代理对）
    // Parse a string (escapes and \uXXX surrogate pairs included)
    bool ParseString(std::string& out) {
        SkipTrivia();
        if (pos >= text.size() || text[pos] != '"') return false;
        ++pos;
        out.clear();
        while (pos < text.size()) {
            const char c = text[pos++];
            if (c == '"') return true;
            if (c == '\\') {
                if (pos >= text.size()) return false;
                const char esc = text[pos++];
                switch (esc) {
                case '"': out += '"'; break;
                case '\\': out += '\\'; break;
                case '/': out += '/'; break;
                case 'b': out += '\b'; break;
                case 'f': out += '\f'; break;
                case 'n': out += '\n'; break;
                case 'r': out += '\r'; break;
                case 't': out += '\t'; break;
                case 'u': {
                    // 读取 4 位十六进制，处理代理对
                    // Read 4 hex digits, handling surrogate pairs
                    auto readHex4 = [&](unsigned& value) {
                        if (pos + 4 > text.size()) return false;
                        value = 0;
                        for (int i = 0; i < 4; ++i) {
                            const char h = text[pos++];
                            value <<= 4;
                            if (h >= '0' && h <= '9') value |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') value |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') value |= static_cast<unsigned>(h - 'A' + 10);
                            else return false;
                        }
                        return true;
                    };
                    unsigned cp = 0;
                    if (!readHex4(cp)) return false;
                    if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= text.size() && text[pos] == '\\' && text[pos + 1] == 'u') {
                        pos += 2;
                        unsigned low = 0;
                        if (!readHex4(low)) return false;
                        if (low >= 0xDC00 && low <= 0xDFFF)
                            cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
                    }
                    // 编码为 UTF-8
                    // Encode as UTF-8
                    if (cp < 0x80) out += static_cast<char>(cp);
                    else if (cp < 0x800) {
                        out += static_cast<char>(0xC0 | (cp >> 6));
                        out += static_cast<char>(0x80 | (cp & 0x3F));
                    } else if (cp < 0x10000) {
                        out += static_cast<char>(0xE0 | (cp >> 12));
                        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (cp & 0x3F));
                    } else {
                        out += static_cast<char>(0xF0 | (cp >> 18));
                        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
                        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
                        out += static_cast<char>(0x80 | (cp & 0x3F));
                    }
                    break;
                }
                default: return false;
                }
                continue;
            }
            out += c;
        }
        return false;
    }

    bool ParseValue(JsonValue& out, std::size_t depth) {
        if (depth > kMaxDepth) return false;
        SkipTrivia();
        if (pos >= text.size()) return false;
        const char c = text[pos];
        if (c == '{') {
            ++pos;
            out.type = JsonValue::Type::Object;
            out.object.clear();
            SkipTrivia();
            if (Consume('}')) return true;
            for (;;) {
                std::string key;
                if (!ParseString(key)) return false;
                if (!Consume(':')) return false;
                JsonValue value;
                if (!ParseValue(value, depth + 1)) return false;
                out.object.emplace_back(std::move(key), std::move(value));
                SkipTrivia();
                if (Consume('}')) return true;
                // 尾逗号允许：遇到 } 直接结束
                // Trailing comma allowed: a closing brace right after the comma ends the object
                if (!Consume(',')) return false;
                SkipTrivia();
                if (Consume('}')) return true;
            }
        }
        if (c == '[') {
            ++pos;
            out.type = JsonValue::Type::Array;
            out.array.clear();
            SkipTrivia();
            if (Consume(']')) return true;
            for (;;) {
                JsonValue value;
                if (!ParseValue(value, depth + 1)) return false;
                out.array.push_back(std::move(value));
                SkipTrivia();
                if (Consume(']')) return true;
                if (!Consume(',')) return false;
                SkipTrivia();
                if (Consume(']')) return true;
            }
        }
        if (c == '"') {
            out.type = JsonValue::Type::String;
            return ParseString(out.str);
        }
        if (text.compare(pos, 4, "true") == 0) { pos += 4; out.type = JsonValue::Type::Bool; out.boolean = true; return true; }
        if (text.compare(pos, 5, "false") == 0) { pos += 5; out.type = JsonValue::Type::Bool; out.boolean = false; return true; }
        if (text.compare(pos, 4, "null") == 0) { pos += 4; out.type = JsonValue::Type::Null; return true; }
        // 数字
        // Number
        const std::size_t start = pos;
        if (pos < text.size() && text[pos] == '-') ++pos;
        bool digits = false;
        while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) { ++pos; digits = true; }
        if (pos < text.size() && text[pos] == '.') {
            ++pos;
            while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) { ++pos; digits = true; }
        }
        if (pos < text.size() && (text[pos] == 'e' || text[pos] == 'E')) {
            ++pos;
            if (pos < text.size() && (text[pos] == '+' || text[pos] == '-')) ++pos;
            while (pos < text.size() && std::isdigit(static_cast<unsigned char>(text[pos]))) ++pos;
        }
        if (!digits) return false;
        out.type = JsonValue::Type::Number;
        out.numberRaw = text.substr(start, pos - start);
        out.number = std::strtod(out.numberRaw.c_str(), nullptr);
        return true;
    }
};

} // namespace

bool ParseJson(const std::string& text, JsonValue& out) {
    if (text.size() > kMaxInputBytes) return false;
    Parser parser(text);
    if (!parser.ParseValue(out, 0)) return false;
    parser.SkipTrivia();
    return !parser.failed && parser.pos >= text.size();
}

} // namespace cmm::ini_bridge
