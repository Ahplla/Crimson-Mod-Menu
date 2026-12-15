#pragma once
// 文件用途：宿主托管的模组设置存储（每个模组一个 INI，保留未加载页签与未知键，原子写入）
// File purpose: host-managed mod settings storage (one INI per mod, keeps unloaded tabs and unknown keys, atomic writes)
#include "cmm_registry.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cmm {

struct StoredEntry {
    std::string tab_key, item_key;
    OwnedSettingValue value;
};

// 存储层只负责文件与编码；值是否适用于具体控件由注册表校验。
// The store only handles files and encoding; whether a value suits a control is checked by the registry.
class ModPersistenceStore {
public:
    static ModPersistenceStore& Instance();

    // 默认目录为宿主模块同名的 .mods 文件夹；测试可改用临时目录，修改会清空缓存。
    // The default directory is the .mods folder named after the host module; tests may use a temp folder, which clears the cache.
    void SetDirectory(std::wstring directory);
    std::wstring GetDirectory() const;
    std::wstring PathFor(const std::string& mod_id) const;
    // 清除启用状态与缓存（单元测试使用）。
    // Clear enabled state and the cache (used by unit tests).
    void Clear();

    bool Enable(const std::string& mod_id, std::uint32_t flags);
    void EndRegistration(const std::string& mod_id);
    bool IsEnabled(const std::string& mod_id) const;

    // 读取单个或整个页签的已存储值；文件缺失或无法读取时为空。
    // Read one stored value or a whole tab; empty when the file is missing or unreadable.
    bool GetValue(const std::string& mod_id, const std::string& tab_key, const std::string& item_key, OwnedSettingValue& out);
    std::unordered_map<std::string, OwnedSettingValue> GetTabValues(const std::string& mod_id, const std::string& tab_key);

    // 重新读取磁盘文件，清除 cleared_tabs 小节后合并条目并原子写回；文件存在但无法读取时拒绝覆盖。
    // Re-read the file, drop the cleared_tabs sections, merge the entries and write atomically; refuse to overwrite an existing unreadable file.
    bool Save(const std::string& mod_id, const std::vector<StoredEntry>& entries, const std::vector<std::string>& cleared_tabs);

    // 类型标签编码：b:1、i:-3、f:0.5、s:转义文本、c:RRGGBBAA。
    // Type-tagged encoding: b:1, i:-3, f:0.5, s:escaped text, c:RRGGBBAA.
    static std::string EncodeValue(const OwnedSettingValue& value);
    static bool DecodeValue(std::string_view text, OwnedSettingValue& out);

private:
    ModPersistenceStore() = default;
    struct CachedFile;
    CachedFile& LoadLocked(const std::string& mod_id);

    mutable std::mutex m_mutex;
    std::wstring m_directory;
    std::unordered_map<std::string, std::shared_ptr<CachedFile>> m_cache;
    // 启用集合单独加锁，注册表持锁查询时不会等待磁盘读写。
    // The enabled set has its own lock so registry queries under its lock never wait for disk I/O.
    mutable std::mutex m_enabled_mutex;
    std::unordered_set<std::string> m_enabled;
};

// 模组文件托管：每个模组在 CrimsonModMenu\<模组> 下拥有独立目录，供 ini、日志与其它文件共用
// Mod file hosting: every mod owns a folder under CrimsonModMenu\<mod> shared by its ini, logs and other files
// 解析命名空间内的相对路径；拒绝绝对路径、盘符与 .. 段
// Resolve a relative path inside the mod namespace; absolute paths, drive letters and .. segments are rejected
bool ModFilePath(const std::string& mod_id, const char* relative, std::wstring* out_path);
// 返回模组数据目录，目录不存在时创建
// Return the mod data folder, creating it when missing
bool ModDataDirectoryPath(const std::string& mod_id, std::wstring* out_dir);
// 在命名空间内打开文件，mode 位含义与 CrimsonFileMode 一致
// Open a file inside the namespace, with mode bits matching CrimsonFileMode
void* ModFileOpen(const std::string& mod_id, const char* relative, std::uint32_t mode);
// 同卷原子替换，用于配置与索引写回
// Atomic replace on the same volume, used when rewriting configuration or index files
bool ModFileReplace(const std::string& mod_id, const char* temporary_relative, const char* target_relative);
// 删除命名空间内的文件，返回 1 表示已删除或本就不存在
// Delete a file inside the namespace, returning 1 when it is gone afterwards
bool ModFileDelete(const std::string& mod_id, const char* relative);
// 把玩家目录下的旧文件导入命名空间，overwrite 为 0 时保留已有目标
// Import a legacy file from the player folder into the namespace, keeping an existing target when overwrite is 0
bool ModFileImportLegacy(const std::string& mod_id, const char* source_path, const char* target_relative, bool overwrite);
// 旧布局用 <小写名>~<大小写位图> 命名目录与 ini；返回还原后的原始 mod id，名字不含该后缀时返回空串
// The old layout named folders and ini files <lowercase>~<case bitmap>; return the restored mod id, or empty without that suffix
std::wstring RestoreLegacyModId(const std::wstring& name);
// 宿主自身文件托管：目录名取宿主 id，与模组目录并列，宿主与它注册的模组共用同一套接口
// Host file hosting: the folder is named after the host id and sits beside mod folders, so the host uses one interface with the mods it registers
bool HostManagedFolderPath(std::wstring* out_dir);
bool HostManagedFilePath(const char* relative, std::wstring* out_path);
bool HostManagedImportLegacy(const char* source_path, const char* target_relative, bool overwrite);

// 通用 INI 文档与原子更新；事务参数为借用句柄，release 不会提前销毁它们。
// Generic INI documents and atomic updates; transaction arguments are borrowed handles that release cannot destroy early.
CrimsonIniHandle ModIniParse(const void* data, std::uint32_t bytes);
void ModIniRelease(CrimsonIniHandle handle);
std::int64_t ModIniGet(CrimsonIniHandle handle, const char* section, const char* key, char* output, std::uint32_t capacity);
int ModIniVisit(CrimsonIniHandle handle, CrimsonIniVisitFn visit, void* context);
int ModIniSet(CrimsonIniHandle handle, const char* section, const char* key, const char* value);
int ModIniAppend(CrimsonIniHandle handle, const char* text, std::uint32_t bytes);
std::int64_t ModIniCopyText(CrimsonIniHandle handle, char* output, std::uint32_t capacity);
// 删除指定小节下的全部键值行，同时保留小节标题与注释行
// Remove all key-value lines in the specified section while preserving its header and comment lines
int ModIniClearSectionEntries(CrimsonIniHandle handle, const char* section);
// 读取文件并解码为 UTF-8：区分不存在、读取成功与读取失败（存在但不可读或超限）
// Read a file and decode it to UTF-8: distinguish missing, loaded and failed (existing but unreadable or oversized)
enum class ModIniReadStatus { Ok, Missing, Failed };
ModIniReadStatus ModIniReadFileUtf8(const std::wstring& path, std::uint64_t max_bytes, bool allow_ansi_fallback, std::string* out_utf8);
// 通过共享原子写盘事务将完整文本写入指定路径（先写 .tmp 再替换）
// Write complete text to the given path via the shared atomic write transaction (.tmp then replace)
bool ModIniWriteFileAtomically(const std::wstring& path, const std::string& content);
// 返回 -1 为现有编码无效、0 为操作失败、1 为未变化、2 为已提交；只有 output 可修改，空回调原子恢复模板。
// Return -1 for invalid existing encoding, 0 on failure, 1 when unchanged or 2 after commit; only output is writable, and a null callback atomically restores the template.
int ModIniUpdate(const char* mod_id, const char* relative, const char* template_utf8,
    std::uint32_t template_bytes, CrimsonIniUpdateFn update, void* context);
bool ModFileCopy(const std::string& mod_id, const char* source_relative, const char* target_relative, bool overwrite);

} // namespace cmm
