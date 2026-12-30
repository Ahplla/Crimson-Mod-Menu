// INI 桥接运行时实现：后台线程扫描 bin64 及 scripts/plugins 目录、监听文件变化、注册与注销 ini mod
// INI bridge runtime implementation: background thread scanning bin64 plus scripts/plugins directories, watching file changes, registering and unregistering ini mods
#include "runtime.h"

#include "bridge.h"
#include "core/cmm_config.h"
#include "heuristics.h"
#include "inimeta.h"
#include "orphan_detector.h"
#include "mod_discovery/cmm_registry.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cmm::ini_bridge {
namespace {

// 扫描间隔与完整目录扫描的周期（tick 数）
// Scan interval and the full directory rescan period (in ticks)
constexpr DWORD kTickMs = 500;
constexpr int kFullScanEvery = 10;

std::mutex g_lifecycleMutex;
HANDLE g_worker = nullptr;
HANDLE g_stopEvent = nullptr;
CrimsonModMenuApiV1 g_api{};

// 本模块所在目录（bin64）
// Directory of this module (bin64)
std::wstring ModuleDir() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&ModuleDir), &module)) return {};
    wchar_t buffer[32768];
    const DWORD len = GetModuleFileNameW(module, buffer, static_cast<DWORD>(std::size(buffer)));
    if (len == 0 || len >= std::size(buffer)) return {};
    std::wstring path(buffer, len);
    const auto sep = path.find_last_of(L"\\/");
    return sep == std::wstring::npos ? std::wstring() : path.substr(0, sep);
}

// 小写化宽字符串
// Lowercase a wide string
std::wstring LowerWide(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

// 小写化 UTF-8 字符串（仅处理 ASCII，语言标签与文件名够用）
// Lowercase a UTF-8 string (ASCII only, sufficient for language tags and file names)
std::string LowerUtf8(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// 宽字符串转 UTF-8
// Wide string to UTF-8
std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// 读取整个文件字节（带尺寸上限）
// Read whole file bytes (with a size cap)
bool ReadFileBytes(const std::wstring& path, std::string& out) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    out.clear();
    for (;;) {
        char buffer[65536];
        DWORD read = 0;
        if (!ReadFile(file, buffer, sizeof(buffer), &read, nullptr)) { CloseHandle(file); return false; }
        if (read == 0) break;
        out.append(buffer, read);
        if (out.size() > 16u * 1024u * 1024u) { CloseHandle(file); return false; }
    }
    CloseHandle(file);
    return true;
}

// 判断元数据文本是 JSON 还是带注释的默认 ini，并解析
// Judge whether a metadata text is JSON or an annotated default ini, and parse it
bool ParseMetaText(const std::string& bytes, IniMeta& out) {
    std::size_t pos = 0;
    while (pos < bytes.size() && (bytes[pos] == ' ' || bytes[pos] == '\t' || bytes[pos] == '\r' || bytes[pos] == '\n')) ++pos;
    if (pos < bytes.size() && bytes[pos] == '{') return ParseIniMetaJson(bytes, out);
    return ParseIniMetaAnnotatedIni(bytes, out);
}

// 元数据源缓存：路径 + 写入时间 -> 解析结果，避免每轮重复解析大型 asi
// Metadata source cache: path + write time -> parse result, avoiding re-parsing large asis every round
struct MetaSourceCache {
    struct Entry {
        unsigned long long writeTime = 0;
        bool exists = false;
        // 目标 ini 文件名（小写）-> 元数据
        // Target ini file name (lowercase) -> metadata
        std::vector<std::pair<std::string, IniMeta>> metas;
    };
    std::map<std::wstring, Entry> entries;

    // 取不含扩展名的文件名并小写
    // Lowercase file base name without extension
    static std::string BaseLower(const std::wstring& path) {
        const auto sep = path.find_last_of(L"\\/");
        const auto dot = path.find_last_of(L'.');
        const std::size_t begin = sep == std::wstring::npos ? 0 : sep + 1;
        return LowerUtf8(WideToUtf8(path.substr(begin, dot == std::wstring::npos || dot < begin ? std::wstring::npos : dot - begin)));
    }

    // 获取某个侧卡或 asi 的元数据列表（按目标 ini 文件名索引）
    // Get the metadata list of a sidecar or asi (indexed by target ini file name)
    const std::vector<std::pair<std::string, IniMeta>>& Get(const std::wstring& path, bool embedded) {
        auto& entry = entries[path];
        const unsigned long long writeTime = FileWriteTime(path);
        const bool exists = writeTime != 0;
        if (entry.exists == exists && entry.writeTime == writeTime) return entry.metas;
        entry.writeTime = writeTime;
        entry.exists = exists;
        entry.metas.clear();
        if (!exists) return entry.metas;
        std::vector<std::string> texts;
        if (embedded) {
            texts = ReadEmbeddedMetaTexts(path);
        } else {
            std::string bytes;
            if (ReadFileBytes(path, bytes)) texts.push_back(std::move(bytes));
        }
        for (const auto& text : texts) {
            IniMeta meta;
            if (!ParseMetaText(text, meta)) continue;
            // 默认目标：与文件同名的 ini；元数据 ini 字段覆盖
            // Default target: the ini sharing the file's name; the metadata ini field overrides
            std::string target = meta.iniFile.empty() ? BaseLower(path) + ".ini" : LowerUtf8(meta.iniFile);
            entry.metas.emplace_back(std::move(target), std::move(meta));
        }
        return entry.metas;
    }
};

// 运行时状态（modsMutex 保护 mods 映射表的跨线程读写）
// Runtime state (modsMutex guards cross-thread access to the mods map)
struct Runtime {
    std::wstring rootDir;
    std::mutex modsMutex;
    std::map<std::string, std::unique_ptr<BridgeMod>> mods; // modId -> mod
    MetaSourceCache cache;
    // 每个 mod 已发布的 tooltip 键（tabKey, itemKey），用于清理失效项
    // Published tooltip keys per mod (tabKey, itemKey), used to clear stale entries
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> publishedTooltips;
    OrphanDetector orphanDetector;
    std::string currentLang;
    int tick = 0;
};

Runtime g_runtime;

// 枚举目录下的指定扩展名文件（不递归）
// Enumerate files with a given extension in a directory (non-recursive)
std::vector<std::wstring> EnumerateFiles(const std::wstring& dir, const wchar_t* extension) {
    std::vector<std::wstring> out;
    std::wstring pattern = dir + L"\\*" + extension;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) return out;
    do {
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        out.push_back(dir + L"\\" + data.cFileName);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    return out;
}

// 取文件名（含扩展名）的小写形式
// Lowercase file name (with extension)
std::wstring FileNameLower(const std::wstring& path) {
    const auto sep = path.find_last_of(L"\\/");
    return LowerWide(sep == std::wstring::npos ? path : path.substr(sep + 1));
}

// 取不含扩展名的文件名
// File name without extension
std::string BaseNameUtf8(const std::wstring& path) {
    const auto sep = path.find_last_of(L"\\/");
    const auto dot = path.find_last_of(L'.');
    const std::size_t begin = sep == std::wstring::npos ? 0 : sep + 1;
    return WideToUtf8(path.substr(begin, dot == std::wstring::npos || dot < begin ? std::wstring::npos : dot - begin));
}

// 同目录同名的侧卡与插件路径
// Sidecar and plugin paths sharing the same directory and base name
std::wstring ReplaceExtension(const std::wstring& path, const wchar_t* newExt) {
    const auto sep = path.find_last_of(L"\\/");
    const auto dot = path.find_last_of(L'.');
    const std::size_t begin = sep == std::wstring::npos ? 0 : sep + 1;
    const std::size_t end = (dot == std::wstring::npos || dot < begin) ? path.size() : dot;
    return path.substr(0, end) + newExt;
}

// 收集某个 ini 的元数据源并合并；返回是否存在任何侧卡/内嵌元数据
// Collect and merge the metadata sources of one ini; returns whether any sidecar/embedded metadata exists
bool GatherMeta(BridgeMod& mod, Runtime& rt, bool& outUseComments) {
    const std::string iniNameLower = LowerUtf8(WideToUtf8(FileNameLower(mod.iniPath)));
    const std::wstring sidecar = ReplaceExtension(mod.iniPath, L".inimeta");
    const std::wstring asi = ReplaceExtension(mod.iniPath, L".asi");

    bool anySource = false;
    TriState commentsFlag = TriState::Unset;
    // 合并顺序：注释/;@（已在 mod.meta 中）< 侧卡 < 内嵌
    // Merge order: comments/;@ (already in mod.meta) < sidecar < embedded
    const auto& sidecarMetas = rt.cache.Get(sidecar, false);
    for (const auto& entry : sidecarMetas) {
        if (entry.first != iniNameLower) continue;
        anySource = true;
        mod.meta.MergeFrom(entry.second);
        if (entry.second.comments != TriState::Unset) commentsFlag = entry.second.comments;
        else if (commentsFlag == TriState::Unset) commentsFlag = TriState::True; // 侧卡默认开启注释
        // Sidecar defaults comments on
    }
    const auto& embeddedMetas = rt.cache.Get(asi, true);
    for (const auto& entry : embeddedMetas) {
        if (entry.first != iniNameLower) continue;
        anySource = true;
        mod.meta.MergeFrom(entry.second);
        if (entry.second.comments != TriState::Unset) commentsFlag = entry.second.comments;
        else commentsFlag = TriState::False; // 内嵌默认关闭注释
        // Embedded defaults comments off
    }
    // ini 自身的 ;@mod comments= 在元数据未声明时生效
    // The ini's own ;@mod comments= applies when metadata declares nothing
    if (commentsFlag == TriState::Unset && mod.analysis.meta.comments != TriState::Unset)
        commentsFlag = mod.analysis.meta.comments;
    outUseComments = commentsFlag != TriState::False;
    return anySource;
}

// 计算 mod 级 live：元数据声明或注释短语
// Compute mod-level live: metadata declaration or comment phrase
bool ComputeModLive(const BridgeMod& mod) {
    if (mod.meta.live == TriState::True) return true;
    if (HasLivePhrase(mod.analysis.topComments)) return true;
    for (const auto& key : mod.analysis.keys)
        if (HasLivePhrase(key.helpLines)) return true;
    return false;
}

// 发布（或清理）一个 mod 的 tooltip
// Publish (or clear) one mod's tooltips
void PublishTooltips(Runtime& rt, BridgeMod& mod) {
    if (!CRIMSON_API_HAS(g_api, set_item_tooltip)) return;
    const auto tooltips = CollectTooltips(mod, rt.currentLang);
    auto& published = rt.publishedTooltips[mod.modId];
    // 清理已失效的旧 tooltip
    // Clear stale tooltips
    for (const auto& oldKey : published) {
        const bool stillThere = std::any_of(tooltips.begin(), tooltips.end(),
            [&](const BridgeTooltip& tip) { return tip.tabKey == oldKey.first && tip.itemKey == oldKey.second; });
        if (!stillThere) g_api.set_item_tooltip(mod.modId.c_str(), oldKey.first.c_str(), oldKey.second.c_str(), nullptr);
    }
    published.clear();
    for (const auto& tip : tooltips) {
        g_api.set_item_tooltip(mod.modId.c_str(), tip.tabKey.c_str(), tip.itemKey.c_str(), tip.text.c_str());
        published.emplace_back(tip.tabKey, tip.itemKey);
    }
}

// 重新处理一个已知 mod：重载文档、合并元数据、重建模型并刷新宿主
// Reprocess a known mod: reload document, merge metadata, rebuild model and refresh the host
void ReprocessMod(Runtime& rt, BridgeMod& mod) {
    std::lock_guard lock(mod.mutex);
    if (!ReloadDocument(mod)) return;
    // 元数据合并从注释/;@ 结果重新开始
    // Metadata merge restarts from the comments/;@ result
    mod.meta = mod.analysis.meta;
    bool useComments = true;
    mod.hasExplicitMeta = GatherMeta(mod, rt, useComments);
    mod.useComments = useComments;
    mod.modLive = ComputeModLive(mod);
    mod.fallbackName = mod.meta.name.ResolveLine("eng");
    if (mod.fallbackName.empty()) mod.fallbackName = FormatEnglishIdentifier(mod.iniBaseName);
    mod.version = mod.meta.version;
    mod.author = mod.meta.author;
    mod.url = mod.meta.url;
    BuildModel(mod);
    ApplyPendingEdits(mod);
    mod.lastWriteTime = FileWriteTime(mod.iniPath);
}

// 忽略大小写、空白与常见分隔标点（_/-/'/.）规范化字符串，用于原生模组与 INI 模组去重比较
// Normalize a string by lowercasing ASCII and stripping whitespace plus common separator punctuation (_/-/'/.) for native-vs-INI deduplication
std::string NormalizeNoSpaceLower(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (const unsigned char c : text) {
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
            c == '_' || c == '-' || c == '\'' || c == '.') {
            continue;
        }
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

// 从模块句柄提取不含扩展名的文件名（小写 UTF-8）
// Extract the lowercase UTF-8 filename stem (without extension) from a module handle
std::string ModuleStemLower(const std::shared_ptr<void>& modulePtr) {
    if (!modulePtr) return {};
    wchar_t path[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(static_cast<HMODULE>(modulePtr.get()), path, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return {};
    const std::wstring full(path, len);
    const auto sep = full.find_last_of(L"\\/");
    const std::size_t begin = (sep == std::wstring::npos) ? 0 : sep + 1;
    const auto dot = full.find_last_of(L'.');
    const std::size_t count = (dot == std::wstring::npos || dot < begin) ? std::wstring::npos : (dot - begin);
    return LowerUtf8(WideToUtf8(full.substr(begin, count)));
}

// 判断 INI 模组是否与已注册的原生模组重复：ASI 文件名与 INI 同名（含多段后缀如 Mod.user.ini），或注册名称与 INI 解析名称一致
// Check whether an INI mod duplicates a registered native mod: matching ASI/INI filename stem (including compound suffixes like Mod.user.ini), or matching resolved name
bool IsDuplicateOfNativeMod(const BridgeMod& mod, const std::string& lang) {
    const std::string iniStemLower = LowerUtf8(mod.iniBaseName);
    const auto firstDot = iniStemLower.find('.');
    const std::string iniPrimaryStem = (firstDot != std::string::npos && firstDot > 0)
        ? iniStemLower.substr(0, firstDot)
        : std::string{};
    const std::string iniStemNorm = NormalizeNoSpaceLower(mod.iniBaseName);
    const std::string iniPrimaryStemNorm = iniPrimaryStem.empty() ? std::string{} : NormalizeNoSpaceLower(iniPrimaryStem);
    std::string resolvedName = mod.meta.name.ResolveLine(lang);
    if (resolvedName.empty()) resolvedName = mod.meta.name.ResolveLine("eng");
    if (resolvedName.empty()) resolvedName = FormatEnglishIdentifier(mod.iniBaseName);
    const std::string iniNameNorm = NormalizeNoSpaceLower(resolvedName);
    const std::string iniFallbackNorm = NormalizeNoSpaceLower(mod.fallbackName);

    const auto registered = cmm::ModRegistry::Instance().GetModsSnapshot();
    for (const auto& reg : registered) {
        if (reg.mod_id.rfind("ini_", 0) == 0) continue;
        // 规则 1：已注册原生模组的 ASI 名称与 INI 文件名（或复合后缀前缀）相同（忽略大小写）
        // Rule 1: the native mod's ASI filename stem matches the INI stem (or compound-suffix prefix) case-insensitively
        const std::string asiStem = ModuleStemLower(reg.callbackModule);
        if (!asiStem.empty() &&
            ((!iniStemLower.empty() && asiStem == iniStemLower) ||
             (!iniPrimaryStem.empty() && asiStem == iniPrimaryStem))) {
            return true;
        }
        // 规则 2：已注册模组 ID 或名称与 INI 文件名 / 复合前缀 / 解析名称一致（忽略大小写、空白与分隔标点）
        // Rule 2: the registered mod ID or name matches the INI stem / compound prefix / resolved name (ignoring case, whitespace, and separators)
        const std::string regIdNorm = NormalizeNoSpaceLower(reg.mod_id);
        const std::string regNameNorm = NormalizeNoSpaceLower(reg.mod_name);
        const std::string regFallbackNorm = NormalizeNoSpaceLower(reg.fallback_name);
        auto matchesIni = [&](const std::string& candidate) {
            return !candidate.empty() &&
                (candidate == iniStemNorm ||
                 (!iniPrimaryStemNorm.empty() && candidate == iniPrimaryStemNorm) ||
                 candidate == iniNameNorm ||
                 candidate == iniFallbackNorm);
        };
        if (matchesIni(regIdNorm) || matchesIni(regNameNorm) || matchesIni(regFallbackNorm)) return true;
    }
    return false;
}

// 向宿主注册一个已经构建好模型的 INI 模组并发布 tooltip
// Register a prepared INI mod with the host and publish its tooltips
bool RegisterWithHost(Runtime& rt, BridgeMod& mod) {
    if (mod.registered || (mod.model.sections.empty() && mod.model.advancedSections.empty())) return false;
    CrimsonModRegistration reg{};
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = mod.modId.c_str();
    reg.fallback_name = mod.fallbackName.c_str();
    reg.mod_version = mod.version.c_str();
    reg.mod_author = mod.author.c_str();
    reg.has_homepage = 0;
    reg.user_data = &mod;
    reg.get_mod_info = &BridgeGetInfo;
    reg.get_tabs = &BridgeGetTabs;
    reg.get_tab_content = &BridgeGetContent;
    reg.get_homepage = &BridgeGetHomepage;
    reg.on_setting_changed = &BridgeSettingChanged;
    reg.reset_defaults = &BridgeResetDefaults;
    reg.on_save_config = &BridgeSaveConfig;
    if (!g_api.register_mod(&reg)) return false;
    if (!g_api.set_discard_callback(reg.mod_id, &BridgeDiscard, &mod)) {
        mod.registered = !g_api.unregister_mod(reg.mod_id);
        return false;
    }
    mod.registered = true;
    PublishTooltips(rt, mod);
    return true;
}

// 注册一个新发现的 ini mod
// Register a newly discovered ini mod
void RegisterIniMod(Runtime& rt, const std::wstring& iniPath) {
    auto mod = std::make_unique<BridgeMod>();
    mod->iniPath = iniPath;
    mod->iniBaseName = BaseNameUtf8(iniPath);
    mod->modId = MakeModId(iniPath);
    if (rt.mods.find(mod->modId) != rt.mods.end()) return;
    {
        std::lock_guard lock(mod->mutex);
        if (!ReloadDocument(*mod)) return;
        mod->meta = mod->analysis.meta;
        bool useComments = true;
        mod->hasExplicitMeta = GatherMeta(*mod, rt, useComments);
        mod->useComments = useComments;
        mod->modLive = ComputeModLive(*mod);
        mod->fallbackName = mod->meta.name.ResolveLine("eng");
        if (mod->fallbackName.empty()) mod->fallbackName = FormatEnglishIdentifier(mod->iniBaseName);
        mod->version = mod->meta.version;
        mod->author = mod->meta.author;
        mod->url = mod->meta.url;
        BuildModel(*mod);
    }
    if (mod->model.sections.empty() && mod->model.advancedSections.empty()) return;

    const bool duplicate = IsDuplicateOfNativeMod(*mod, rt.currentLang);
    mod->orphaned = rt.orphanDetector.IsOrphaned(*mod, mod->hasExplicitMeta);
    const bool showOrphaned = cmm::HostConfigStore::Instance().GetSnapshot().show_orphaned_ini_mods;
    BridgeMod* raw = mod.get();
    const std::string modId = mod->modId;
    {
        std::lock_guard modsLock(rt.modsMutex);
        rt.mods.emplace(modId, std::move(mod));
    }
    if (!duplicate && (!raw->orphaned || showOrphaned)) RegisterWithHost(rt, *raw);
}

// 注销一个已移除的 ini mod
// Unregister a removed ini mod
using UnregisterFn = decltype(CrimsonModMenuApiV1::unregister_mod);

bool UnregisterIniMod(Runtime& rt, std::string modId, UnregisterFn unregisterMod) {
    const auto it = rt.mods.find(modId);
    if (it == rt.mods.end()) return true;
    // 仅工作线程或已等待它退出的停止线程可移除记录。注销失败时保留回调上下文。
    // Only the worker or its joiner removes entries. Keep the context alive if retirement fails.
    if (it->second->registered && !unregisterMod(modId.c_str())) return false;
    it->second->registered = false;
    rt.publishedTooltips.erase(modId);
    std::unique_ptr<BridgeMod> removedMod;
    {
        std::lock_guard modsLock(rt.modsMutex);
        removedMod = std::move(it->second);
        rt.mods.erase(it);
    }
    return true;
}

void UnregisterAll(Runtime& rt, UnregisterFn unregisterMod) {
    for (auto it = rt.mods.begin(); it != rt.mods.end();) {
        const auto current = it++;
        UnregisterIniMod(rt, current->first, unregisterMod);
    }
}

// 完整目录扫描：发现新增与移除的 ini
// Full directory scan: discover added and removed inis
void FullScan(Runtime& rt) {
    rt.orphanDetector.Refresh(rt.rootDir);
    std::vector<std::wstring> dirs = { rt.rootDir, rt.rootDir + L"\\scripts", rt.rootDir + L"\\plugins" };
    std::vector<std::wstring> found;
    for (const auto& dir : dirs) {
        if (dir.empty()) continue;
        for (auto& path : EnumerateFiles(dir, L".ini")) {
            // 跳过宿主自身的旧配置位置
            // Skip the host's own legacy config location
            if (FileNameLower(path) == L"crimsonmodmenu.ini" &&
                LowerWide(path.substr(0, path.find_last_of(L"\\/"))) == LowerWide(rt.rootDir)) continue;
            found.push_back(std::move(path));
        }
    }
    // 移除
    // Removed
    std::vector<std::string> removed;
    for (const auto& entry : rt.mods) {
        const bool stillThere = std::any_of(found.begin(), found.end(),
            [&](const std::wstring& path) { return LowerWide(path) == LowerWide(entry.second->iniPath); });
        if (!stillThere) removed.push_back(entry.first);
    }
    for (const auto& modId : removed) UnregisterIniMod(rt, modId, g_api.unregister_mod);
    // 新增
    // Added
    for (const auto& path : found) {
        const std::string modId = MakeModId(path);
        if (rt.mods.find(modId) == rt.mods.end()) RegisterIniMod(rt, path);
    }
}

// 检查已知 mod 的文件变化（ini 本体与元数据源）以及原生模组去重状态
// Check known mods for file changes (the ini itself and its metadata sources) and native-mod deduplication state
void CheckKnownMods(Runtime& rt) {
    const bool showOrphaned = cmm::HostConfigStore::Instance().GetSnapshot().show_orphaned_ini_mods;
    for (auto& entry : rt.mods) {
        auto& mod = *entry.second;
        const unsigned long long iniTime = FileWriteTime(mod.iniPath);
        const unsigned long long sidecarTime = FileWriteTime(ReplaceExtension(mod.iniPath, L".inimeta"));
        const unsigned long long asiTime = FileWriteTime(ReplaceExtension(mod.iniPath, L".asi"));
        const bool fileChanged =
            (iniTime != mod.lastWriteTime || sidecarTime != mod.lastSidecarTime || asiTime != mod.lastAsiTime);
        if (fileChanged) {
            mod.lastSidecarTime = sidecarTime;
            mod.lastAsiTime = asiTime;
            ReprocessMod(rt, mod);
        }
        mod.orphaned = rt.orphanDetector.IsOrphaned(mod, mod.hasExplicitMeta);
        const bool duplicate = IsDuplicateOfNativeMod(mod, rt.currentLang);
        const bool shouldHide = duplicate || (mod.orphaned && !showOrphaned);
        if (shouldHide) {
            if (mod.registered && g_api.unregister_mod(mod.modId.c_str())) {
                mod.registered = false;
                rt.publishedTooltips.erase(mod.modId);
            }
            continue;
        }
        if (!mod.registered) {
            RegisterWithHost(rt, mod);
            continue;
        }
        if (fileChanged) {
            // 内容与列表信息都可能变化，刷新一般/高级页签与模组列表
            // Content and list info may both change; refresh both General/Advanced tabs and the mod list
            g_api.refresh(mod.modId.c_str(), kTabKey, CRIMSON_REFRESH_TAB);
            g_api.refresh(mod.modId.c_str(), kAdvancedTabKey, CRIMSON_REFRESH_TAB);
            g_api.refresh(mod.modId.c_str(), nullptr, CRIMSON_REFRESH_MOD);
            PublishTooltips(rt, mod);
        }
    }
}

// 查询宿主当前语言
// Query the host's current language
std::string QueryActiveLanguage() {
    if (!CRIMSON_API_HAS(g_api, copy_active_language)) return {};
    char code[64] = {};
    if (!g_api.copy_active_language(code, sizeof(code))) return {};
    return code;
}

DWORD WINAPI WorkerMain(void*) {
    g_runtime.rootDir = ModuleDir();
    if (g_runtime.rootDir.empty()) return 1;
    g_runtime.currentLang = QueryActiveLanguage();
    FullScan(g_runtime);
    for (;;) {
        if (WaitForSingleObject(g_stopEvent, kTickMs) != WAIT_TIMEOUT) break;
        ++g_runtime.tick;
        // 语言变化：重新发布 tooltip 并刷新各 mod 的本地化内容
        // Language change: republish tooltips and refresh each mod's localized content
        const std::string lang = QueryActiveLanguage();
        if (!lang.empty() && lang != g_runtime.currentLang) {
            g_runtime.currentLang = lang;
            for (auto& entry : g_runtime.mods) {
                if (!entry.second->registered) continue;
                PublishTooltips(g_runtime, *entry.second);
                g_api.refresh(entry.first.c_str(), nullptr, CRIMSON_REFRESH_MOD);
            }
        }
        CheckKnownMods(g_runtime);
        if (g_runtime.tick % kFullScanEvery == 0) FullScan(g_runtime);
    }
    return 0;
}

} // namespace

#ifdef CMM_UNIT_TESTS
bool TestIniRetirement() {
    Runtime rt;
    for (const char* id : {"first", "second", "third"}) {
        auto mod = std::make_unique<BridgeMod>();
        mod->registered = true;
        mod->modId = id;
        rt.mods.emplace(id, std::move(mod));
        rt.publishedTooltips[id] = {};
    }
    auto* retained = rt.mods.at("first").get();
    UnregisterAll(rt, [](const char* id) -> int { return std::string(id) != "first"; });
    if (rt.mods.size() != 1 || !rt.mods.contains("first") || rt.mods.at("first").get() != retained ||
        !retained->registered || rt.publishedTooltips.size() != 1 || !rt.publishedTooltips.contains("first"))
        return false;
    UnregisterAll(rt, [](const char*) -> int { return 1; });
    return rt.mods.empty() && rt.publishedTooltips.empty();
}
#endif

void Start() {
    std::lock_guard lifecycle(g_lifecycleMutex);
    if (g_worker) return;
    if (!g_api.register_mod && !CrimsonModMenu_GetApi(1, &g_api, sizeof(g_api))) return;
    if (!CRIMSON_API_HAS(g_api, register_mod) || !CRIMSON_API_HAS(g_api, unregister_mod) ||
        !CRIMSON_API_HAS(g_api, set_discard_callback) || !CRIMSON_API_HAS(g_api, refresh)) return;
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_stopEvent) return;
    g_worker = CreateThread(nullptr, 0, &WorkerMain, nullptr, 0, nullptr);
    if (!g_worker) {
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
}

void Stop() {
    std::lock_guard lifecycle(g_lifecycleMutex);
    if (g_worker) {
        if (!SetEvent(g_stopEvent) || WaitForSingleObject(g_worker, INFINITE) != WAIT_OBJECT_0) return;
        CloseHandle(g_worker);
        g_worker = nullptr;
        CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }
    UnregisterAll(g_runtime, g_api.unregister_mod);
}

bool TogglePlainTextMode(const std::string& modId) {
    bool refreshed = false;
    {
        std::lock_guard modsLock(g_runtime.modsMutex);
        const auto it = g_runtime.mods.find(modId);
        if (it == g_runtime.mods.end() || !it->second || !it->second->registered) return false;
        std::lock_guard modLock(it->second->mutex);
        it->second->plainText = !it->second->plainText;
        refreshed = true;
    }
    if (refreshed && CRIMSON_API_HAS(g_api, refresh)) {
        g_api.refresh(modId.c_str(), kTabKey, CRIMSON_REFRESH_TAB);
        g_api.refresh(modId.c_str(), kAdvancedTabKey, CRIMSON_REFRESH_TAB);
    }
    return refreshed;
}

} // namespace cmm::ini_bridge
