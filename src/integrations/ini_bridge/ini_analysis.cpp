// INI 桥接的 ini 遍历分析实现：注释块归属、;@ 指令挂载、小组标题、笔记与顶部描述提取
// ini walk analysis implementation for the INI bridge: comment block attribution, ;@ directive mounting, group headings, notes and top description extraction
#include "ini_analysis.h"

#include <cctype>

namespace cmm::ini_bridge {
namespace {

// 裁剪首尾空白
// Trim leading and trailing whitespace
std::string Trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = s.find_last_not_of(" \t\r\n");
    return s.substr(first, last - first + 1);
}

// 去掉注释前缀后剩余的文本
// Text remaining after stripping the comment prefix
std::string CommentBody(const std::string& line) {
    std::string trimmed = Trim(line);
    if (!trimmed.empty() && (trimmed[0] == ';' || trimmed[0] == '#')) trimmed = trimmed.substr(1);
    return Trim(trimmed);
}

} // namespace

bool IsDirectiveLine(const std::string& commentLine) {
    const std::string trimmed = Trim(commentLine);
    return trimmed.size() >= 2 && (trimmed[0] == ';' || trimmed[0] == '#') && trimmed[1] == '@';
}

bool ParseGroupHeading(const std::string& commentLine, std::string& outName) {
    const std::string trimmed = Trim(commentLine);
    if (trimmed.empty() || (trimmed[0] != ';' && trimmed[0] != '#')) return false;
    std::size_t pos = 1;
    while (pos < trimmed.size() && (trimmed[pos] == ' ' || trimmed[pos] == '\t')) ++pos;
    std::size_t dashes = 0;
    while (pos < trimmed.size() && trimmed[pos] == '-') { ++pos; ++dashes; }
    if (dashes < 3) return false;
    while (pos < trimmed.size() && (trimmed[pos] == ' ' || trimmed[pos] == '\t')) ++pos;
    if (pos >= trimmed.size()) return false;
    outName = Trim(trimmed.substr(pos));
    return !outName.empty();
}

IniAnalysis AnalyzeIni(const IniDocument& doc) {
    IniAnalysis result;
    const auto& lines = doc.Lines();
    std::string currentSection;
    std::vector<std::string> pendingComments;
    std::vector<std::string> pendingDirectives;
    bool prevLineWasKey = false;
    std::vector<std::string> lastKeyHelp;
    bool seenContent = false;
    bool topBlockOpen = true;

    auto flushNote = [&](std::size_t lineIndex) {
        if (pendingComments.empty()) return;
        IniNoteInfo note;
        note.section = currentSection;
        note.lines = pendingComments;
        note.lineIndex = lineIndex;
        result.notes.push_back(std::move(note));
        pendingComments.clear();
    };

    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        switch (line.kind) {
        case IniLineKind::Blank:
            // 空行把上方注释块变为原位笔记，并打断“紧邻上方”关系
            // A blank line turns the comment block above into an in-place note and breaks direct adjacency
            flushNote(i);
            prevLineWasKey = false;
            topBlockOpen = false;
            break;
        case IniLineKind::Comment: {
            if (IsDirectiveLine(line.text)) {
                // ;@mod 立即作用于 mod 级；其余指令挂起等待下一个键或段标题
                // ;@mod applies to the mod level at once; other directives wait for the next key or section header
                const std::string body = Trim(line.text.substr(2));
                if (body.size() > 3 && (body[0] == 'm' || body[0] == 'M') &&
                    (body[1] == 'o' || body[1] == 'O') && (body[2] == 'd' || body[2] == 'D') &&
                    std::isspace(static_cast<unsigned char>(body[3]))) {
                    ApplyDirectiveLine(line.text, result.meta, nullptr, nullptr);
                } else {
                    pendingDirectives.push_back(line.text);
                }
                prevLineWasKey = false;
                break;
            }
            std::string heading;
            if (ParseGroupHeading(line.text, heading)) {
                IniGroupInfo group;
                group.section = currentSection;
                group.name = heading;
                group.lineIndex = i;
                result.groups.push_back(std::move(group));
                pendingComments.clear();
                prevLineWasKey = false;
                topBlockOpen = false;
                break;
            }
            pendingComments.push_back(CommentBody(line.text));
            if (!seenContent && topBlockOpen) result.topComments.push_back(CommentBody(line.text));
            prevLineWasKey = false;
            break;
        }
        case IniLineKind::Section: {
            seenContent = true;
            topBlockOpen = false;
            currentSection = line.section;
            bool known = false;
            for (const auto& s : result.sectionOrder) if (s == currentSection) { known = true; break; }
            if (!known) result.sectionOrder.push_back(currentSection);
            // 挂起的指令作用于该段；上方注释块成为新段起始处的笔记
            // Pending directives apply to this section; the comment block above becomes a note at the start of the new section
            auto& section = result.meta.EnsureSection(currentSection);
            for (const auto& directive : pendingDirectives)
                ApplyDirectiveLine(directive, result.meta, &section, nullptr);
            pendingDirectives.clear();
            if (!pendingComments.empty()) {
                IniNoteInfo note;
                note.section = currentSection;
                note.lines = pendingComments;
                note.lineIndex = i;
                result.notes.push_back(std::move(note));
                pendingComments.clear();
            }
            prevLineWasKey = false;
            break;
        }
        case IniLineKind::KeyValue: {
            seenContent = true;
            topBlockOpen = false;
            IniKeyInfo info;
            info.section = currentSection;
            info.key = line.key;
            info.value = line.value;
            info.lineIndex = i;
            info.helpLines = pendingComments;
            // 紧邻上一个带帮助的键且自己没有注释时共享帮助
            // Share help when directly under a key that had help and having no comment of its own
            if (info.helpLines.empty() && prevLineWasKey) info.helpLines = lastKeyHelp;
            auto& section = result.meta.EnsureSection(currentSection);
            auto& keyMeta = section.EnsureKey(line.key);
            for (const auto& directive : pendingDirectives)
                ApplyDirectiveLine(directive, result.meta, &section, &keyMeta);
            pendingDirectives.clear();
            pendingComments.clear();
            lastKeyHelp = info.helpLines;
            prevLineWasKey = true;
            result.keys.push_back(std::move(info));
            break;
        }
        default:
            pendingComments.clear();
            prevLineWasKey = false;
            topBlockOpen = false;
            break;
        }
    }
    return result;
}

} // namespace cmm::ini_bridge
