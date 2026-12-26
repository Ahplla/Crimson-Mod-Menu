#pragma once

// 文件用途：INI 桥接自用的最小 JSON 解析器（允许注释与尾逗号，对象保序）
// File purpose: minimal JSON parser for the INI bridge (comments and trailing commas allowed, object order preserved)

#include <string>
#include <utility>
#include <vector>

namespace cmm::ini_bridge {

// JSON 值；对象成员按出现顺序保存，段与键的顺序因此得以保留
// JSON value; object members are kept in appearance order so section and key order is preserved
struct JsonValue {
    enum class Type : std::uint8_t { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    // 数字的原始文本，整数判断与格式化回写使用它
    // Raw text of the number, used for integer checks and format-preserving write-back
    std::string numberRaw;
    std::string str;
    std::vector<JsonValue> array;
    std::vector<std::pair<std::string, JsonValue>> object;

    // 按键查找对象成员；不存在返回 nullptr
    // Find an object member by key; nullptr when missing
    const JsonValue* Find(const std::string& key) const {
        for (const auto& member : object)
            if (member.first == key) return &member.second;
        return nullptr;
    }
    bool IsString() const { return type == Type::String; }
    bool IsObject() const { return type == Type::Object; }
    bool IsArray() const { return type == Type::Array; }
};

// 解析 JSON 文本；允许 //与/* */注释与尾逗号；失败返回 false
// Parse JSON text; // and /* */ comments and trailing commas are allowed; returns false on failure
bool ParseJson(const std::string& text, JsonValue& out);

} // namespace cmm::ini_bridge
