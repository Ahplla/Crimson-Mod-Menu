#pragma once

// 文件用途：INI 桥接的注释阅读自动推断引擎（仿照 INI Master 从注释与值推断控件类型）
// File purpose: comment-reading inference engine for the INI bridge (infers control types from comments and values, mirroring INI Master)

#include <string>
#include <vector>

#include "ini_analysis.h"
#include "inimeta.h"

namespace cmm::ini_bridge {

// 推断出的控件种类
// Inferred control kinds
enum class InferredKind : std::uint8_t {
    Toggle,
    Number,
    Slider,
    Dropdown,
    Text,
    Keybind
};

// 单个键的推断结果
// Inference result of one key
struct InferredControl {
    InferredKind kind = InferredKind::Text;
    // 数值范围（Slider 与 Number）
    // Numeric range (Slider and Number)
    bool hasMin = false, hasMax = false;
    double min = 0.0, max = 0.0, step = 0.0;
    bool isInteger = true;
    // 枚举选项
    // Enum options
    std::vector<IniMetaOption> options;
    // 允许列表外的值
    // Whether values outside the list are allowed
    bool custom = false;
    // 布尔对应的 ini 字符串
    // ini strings corresponding to the boolean
    std::string trueValue = "1", falseValue = "0";
    // 键位格式：vk、hex 或 name
    // Key format: vk, hex or name
    std::string keyFormat;
    // 键级 live 声明（Unset 表示未声明）
    // Key-level live declaration (Unset means undeclared)
    TriState live = TriState::Unset;
    // 帮助文本是否包含“下次启动生效”类短语
    // Whether the help text contains a takes-effect-next-start phrase
    bool restartPhrase = false;
};

// 依据键的元数据、值与注释帮助推断控件；元数据声明优先
// Infer the control from key metadata, value and comment help; declared metadata wins
InferredControl InferControl(const IniKeyInfo& keyInfo, const IniMetaKey& meta);

// 判断帮助文本是否含“下次启动生效”短语
// Whether the help text contains a takes-effect-next-start phrase
bool HasRestartPhrase(const std::vector<std::string>& helpLines);

// 判断帮助文本是否含“运行中生效”短语（mod 级 live）
// Whether the help text contains a picked-up-while-running phrase (mod-level live)
bool HasLivePhrase(const std::vector<std::string>& helpLines);

} // namespace cmm::ini_bridge
