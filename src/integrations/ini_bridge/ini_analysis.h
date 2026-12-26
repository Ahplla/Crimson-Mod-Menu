#pragma once

// 文件用途：INI 桥接的 ini 遍历分析（注释块归属、;@ 指令挂载、小组标题、笔记与顶部描述）
// File purpose: ini walk analysis for the INI bridge (comment block attribution, ;@ directive mounting, group headings, notes and top description)

#include <cstddef>
#include <string>
#include <vector>

#include "ini_document.h"
#include "inimeta.h"

namespace cmm::ini_bridge {

// 一个键的分析结果
// Analysis result of one key
struct IniKeyInfo {
    std::string section, key, value;
    // 紧邻上方的注释块（不含 ;@ 指令行与小组标题）
    // Comment block directly above (excluding ;@ directive lines and group headings)
    std::vector<std::string> helpLines;
    std::size_t lineIndex = 0;
};

// 原位笔记（注释块后跟空行）
// In-place note (a comment block followed by a blank line)
struct IniNoteInfo {
    std::string section;
    std::vector<std::string> lines;
    std::size_t lineIndex = 0;
};

// 小组标题（; ---- name 形式）
// Group heading (the ; ---- name form)
struct IniGroupInfo {
    std::string section;
    std::string name;
    std::size_t lineIndex = 0;
};

// 整份 ini 的分析结果
// Analysis result of a whole ini
struct IniAnalysis {
    // 由 ;@ 指令填充的元数据
    // Metadata filled by ;@ directives
    IniMeta meta;
    std::vector<IniKeyInfo> keys;
    std::vector<IniNoteInfo> notes;
    std::vector<IniGroupInfo> groups;
    // 文件顶部首个注释块（mod 描述候选）
    // First comment block at the top of the file (candidate for the mod description)
    std::vector<std::string> topComments;
    // 段出现顺序
    // Section appearance order
    std::vector<std::string> sectionOrder;
};

// 遍历 ini 文档产出分析结果
// Walk an ini document and produce the analysis
IniAnalysis AnalyzeIni(const IniDocument& doc);

// 判断注释行是否是小组标题（; ---- name），是则返回标题名
// Whether a comment line is a group heading (; ---- name); returns the heading name when it is
bool ParseGroupHeading(const std::string& commentLine, std::string& outName);

// 判断注释行是否是 ;@ 或 #@ 指令行
// Whether a comment line is a ;@ or #@ directive line
bool IsDirectiveLine(const std::string& commentLine);

} // namespace cmm::ini_bridge
