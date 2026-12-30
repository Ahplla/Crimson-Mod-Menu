#pragma once

// 文件用途：INI 桥接的显示模型、值转换与注册回调（把 ini/inimeta 转换为 Crimson Mod Menu 设置页）
// File purpose: display model, value conversion and registration callbacks of the INI bridge (turns ini/inimeta into Crimson Mod Menu settings pages)

#include <atomic>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "crimson_mod_menu_api.h"
#include "heuristics.h"
#include "ini_analysis.h"
#include "ini_document.h"
#include "inimeta.h"

namespace cmm::ini_bridge {

// 显示模型中的一个设置项
// One setting item in the display model
struct BridgeItem {
    // CMM 设置项键（已消毒且页签内唯一）
    // CMM item key (sanitized and unique within the tab)
    std::string itemKey;
    std::string iniSection, iniKey;
    InferredControl control;
    // 标题与帮助全文（多语言，回调时按语言解析）
    // Title and full help text (localized, resolved per language in callbacks)
    LocalizedText title, description;
    // 仅显式 tooltip 字段产生悬停提示
    // Only an explicit tooltip field produces a hover tooltip
    LocalizedText tooltip;
    // 笔记行（LONG_TEXT 只读块）
    // Note row (read-only LONG_TEXT block)
    bool isNote = false;
    bool hasDefault = false;
    // 默认值的 ini 字符串形式
    // Default value in ini string form
    std::string defaultValue;
    bool hidden = false, readOnly = false;
    bool requiresRestart = true;
};

// 显示模型中的一个分组
// One section in the display model
struct BridgeSection {
    std::string sectionKey;
    LocalizedText title;
    std::vector<BridgeItem> items;
};

struct BridgeModel {
    std::vector<BridgeSection> sections;
    std::vector<BridgeSection> advancedSections;
};

// 一个 ini mod 的全部运行时状态
// Full runtime state of one ini mod
struct BridgeMod {
    std::string modId;
    std::wstring iniPath;
    // ini 文件名（不含目录，不含扩展名），用作兜底名称
    // ini file name (no directory, no extension), used as the fallback name
    std::string iniBaseName;
    mutable std::mutex mutex;
    IniDocument doc;
    IniAnalysis analysis;
    // 已按“注释/;@ < 侧卡 < 内嵌”逐字段合并的元数据
    // Metadata merged field-wise in the order comments/;@ < sidecar < embedded
    IniMeta meta;
    // 是否读取 ini 注释作为帮助（内嵌元数据默认关闭，侧卡默认开启）
    // Whether ini comments are read as help (embedded metadata defaults off, sidecar defaults on)
    bool useComments = true;
    // 是否存在显式元数据（;@mod、.inimeta 侧卡或内嵌元数据）
    // Whether explicit metadata exists (;@mod, .inimeta sidecar, or embedded metadata)
    bool hasExplicitMeta = false;
    // 是否被判定为疑似残留 INI（未关联到已加载 ASI/DLL 或活跃配置链）
    // Whether detected as a suspected orphaned INI (no linked loaded ASI/DLL or active config chain)
    bool orphaned = false;
    // 纯文本值开关：打开后所有控件强制渲染为原始文本输入框（会话内状态）
    // Plain-text-values switch: when on, every control renders as a raw text input (session state)
    bool plainText = false;
    bool modLive = false;
    BridgeModel model;
    // 待保存编辑：itemKey -> ini 字符串值；外部文件变化重载时盖在新内容之上
    // Pending edits: itemKey -> ini string value; laid on top of fresh content after an external reload
    struct PendingEdit {
        std::optional<std::string> original;
        std::string value;
    };
    std::unordered_map<std::string, PendingEdit> pendingEdits;
    // 最后已知的文件写入时间（FILETIME 合并的 64 位）
    // Last known file write times (FILETIME merged to 64 bits)
    std::atomic<unsigned long long> lastWriteTime{0};
    unsigned long long lastSidecarTime = 0;
    unsigned long long lastAsiTime = 0;
    std::atomic<bool> registered{false};
    std::string fallbackName, version, author, url;
};

// 对纯英文标识符格式化加空格（拆分驼峰/下划线并首字母大写）；含空格或非 ASCII 时原样返回
// Format a pure-ASCII identifier with spaces (split CamelCase/snake_case and capitalize words); returns unchanged if spaced or non-ASCII
std::string FormatEnglishIdentifier(const std::string& raw);

// 生成 mod_id：ini_ 前缀 + 规范化路径的 FNV-1a 哈希
// Generate the mod id: ini_ prefix plus the FNV-1a hash of the normalized path
std::string MakeModId(const std::wstring& iniPath);

// 读取文件最后写入时间（FILETIME 合并为 64 位），失败返回 0
// Read the file's last write time (FILETIME merged to 64 bits); returns 0 on failure
unsigned long long FileWriteTime(const std::wstring& path);

// 依据文档、分析与合并后的元数据重建显示模型；调用方须持有 mod.mutex
// Rebuild the display model from the document, analysis and merged metadata; the caller must hold mod.mutex
void BuildModel(BridgeMod& mod);

// 从磁盘重新加载 ini 文档并重新分析；调用方须持有 mod.mutex。之后由调用方合并元数据、调用 BuildModel 与 ApplyPendingEdits
// Reload the ini document from disk and re-analyze; the caller must hold mod.mutex. The caller then merges metadata, calls BuildModel and ApplyPendingEdits
bool ReloadDocument(BridgeMod& mod);

// 把待保存编辑盖到当前文档之上；调用方须持有 mod.mutex
// Lay pending edits onto the current document; the caller must hold mod.mutex
void ApplyPendingEdits(BridgeMod& mod);

// 显式 tooltip 项：所属页签键、设置项键与按语言解析的文本
// Explicit tooltip entry: owning tab key, item key and language-resolved text
struct BridgeTooltip {
    std::string tabKey;
    std::string itemKey;
    std::string text;
};

// 收集显式 tooltip 字段
// Collect explicit tooltip fields
std::vector<BridgeTooltip> CollectTooltips(BridgeMod& mod, const std::string& lang);

// 注册回调；user_data 为 BridgeMod*
// Registration callbacks; user_data is the BridgeMod*
int BridgeGetInfo(const char* lang, CrimsonModInfo* out, void* userData);
int BridgeGetTabs(const char* lang, CrimsonModTabList* out, void* userData);
int BridgeGetContent(const char* tabKey, const char* lang, CrimsonModTabContent* out, void* userData);
int BridgeGetHomepage(const char* lang, CrimsonModHomepage* out, void* userData);
void BridgeSettingChanged(const char* tabKey, const char* itemKey, const CrimsonSettingValue* value, void* userData);
int BridgeDiscard(const char* const*, std::uint32_t, void* userData);
void BridgeSaveConfig(const CrimsonModConfigEntry* entries, unsigned int count, void* userData);
void BridgeResetDefaults(const char* tabKey, void* userData);

// 页签键：常规（一般）与高级选项（所有 ini mod 共用）
// Tab keys: general and advanced (shared by all ini mods)
extern const char kTabKey[];
extern const char kAdvancedTabKey[];

// “纯文本值”开关项的设置项键
// Item key of the plain-text-values toggle
extern const char kPlainTextItemKey[];

} // namespace cmm::ini_bridge
