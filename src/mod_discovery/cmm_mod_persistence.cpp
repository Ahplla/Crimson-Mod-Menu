// 宿主托管的模组设置存储：类型保留的 INI 编码、合并保存与原子写盘
// Host-managed mod settings storage: type-preserving INI encoding, merging saves and atomic writes
#include "cmm_mod_persistence.h"
#include "cmm_control_values.h"
#include "crimson_mod_menu_api.h"
#include "../core/cmm_log.h"

#include <windows.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <limits>

namespace cmm {

namespace {

bool EnsureNestedDirectory(const std::wstring& path);

// 设置文件上限 16 MB；更大的文件视为无法读取，保持原样。
// Settings files are capped at 16 MB; larger files count as unreadable and stay untouched.
constexpr std::uint64_t kMaxStoredFileBytes = 16ull * 1024ull * 1024ull;

bool ValidUtf8(std::string_view text) {
    return text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(text.size()), nullptr, 0) > 0;
}

std::string_view Trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
    return s;
}

// 按行保存文档，未知键、注释和未加载页签的小节在合并后原样保留。
// Line-based document; unknown keys, comments and sections of unloaded tabs survive merges verbatim.
struct StoredLine {
    enum class Kind { Raw, Section, KeyValue };
    Kind kind = Kind::Raw;
    std::string raw, section, key, value;
};

struct StoredDocument {
    std::vector<StoredLine> lines;

    void Parse(std::string_view text) {
        lines.clear();
        std::string section;
        std::size_t cursor = 0;
        while (cursor < text.size()) {
            const std::size_t next = text.find('\n', cursor);
            const std::size_t end = next == std::string_view::npos ? text.size() : next;
            std::string_view line = text.substr(cursor, end - cursor);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            cursor = next == std::string_view::npos ? text.size() : next + 1;
            const auto trimmed = Trim(line);
            if (trimmed.empty() || trimmed.front() == ';' || trimmed.front() == '#') {
                lines.push_back({StoredLine::Kind::Raw, std::string(line), section, {}, {}});
            } else if (trimmed.front() == '[' && trimmed.back() == ']') {
                section = std::string(Trim(trimmed.substr(1, trimmed.size() - 2)));
                lines.push_back({StoredLine::Kind::Section, std::string(line), section, {}, {}});
            } else if (const auto eq = trimmed.find('='); eq != std::string_view::npos) {
                lines.push_back({StoredLine::Kind::KeyValue, {}, section,
                    std::string(Trim(trimmed.substr(0, eq))), std::string(Trim(trimmed.substr(eq + 1)))});
            } else {
                lines.push_back({StoredLine::Kind::Raw, std::string(line), section, {}, {}});
            }
        }
    }

    const std::string* Find(std::string_view section, std::string_view key) const {
        for (const auto& l : lines)
            if (l.kind == StoredLine::Kind::KeyValue && l.section == section && l.key == key) return &l.value;
        return nullptr;
    }

    void Set(const std::string& section, const std::string& key, std::string value) {
        std::size_t last = SIZE_MAX;
        for (std::size_t i = 0; i < lines.size(); ++i) {
            auto& l = lines[i];
            if (l.section != section) continue;
            if (l.kind == StoredLine::Kind::Section) last = i;
            else if (l.kind == StoredLine::Kind::KeyValue) {
                last = i;
                if (l.key == key) { l.value = std::move(value); return; }
            }
        }
        StoredLine kv{StoredLine::Kind::KeyValue, {}, section, key, std::move(value)};
        if (last != SIZE_MAX) {
            lines.insert(lines.begin() + static_cast<std::ptrdiff_t>(last + 1), std::move(kv));
            return;
        }
        if (!lines.empty()) lines.push_back({StoredLine::Kind::Raw, {}, {}, {}, {}});
        lines.push_back({StoredLine::Kind::Section, "[" + section + "]", section, {}, {}});
        lines.push_back(std::move(kv));
    }

    // 删除整个小节（含其注释行），用于恢复默认后未加载的页签。
    // Remove a whole section including its comment lines, used for unloaded tabs after a reset.
    void EraseSection(const std::string& section) {
        if (section.empty()) return;
        std::erase_if(lines, [&](const StoredLine& l) { return l.section == section; });
    }

    std::string Serialize() const {
        std::string out;
        for (const auto& l : lines) {
            if (l.kind == StoredLine::Kind::KeyValue) out += l.key + "=" + l.value;
            else if (l.kind == StoredLine::Kind::Section) out += "[" + l.section + "]";
            else out += l.raw;
            out += "\r\n";
        }
        return out;
    }
};

enum class ReadResult { Missing, Loaded, Unreadable };

// 区分“文件不存在”和“文件存在但无法读取”；只有前者允许新建文件。
// Distinguish a missing file from an existing unreadable one; only the former allows creating a new file.
ReadResult ReadStoredFile(const std::wstring& path, std::string& text) {
    text.clear();
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND ? ReadResult::Missing : ReadResult::Unreadable;
    }
    struct CloseFile { HANDLE value; ~CloseFile() { CloseHandle(value); } } close{file};
    LARGE_INTEGER size{};
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 &&
        static_cast<std::uint64_t>(size.QuadPart) <= kMaxStoredFileBytes;
    if (ok) {
        text.resize(static_cast<std::size_t>(size.QuadPart));
        std::size_t total = 0;
        while (ok && total < text.size()) {
            DWORD read = 0;
            ok = ReadFile(file, text.data() + total, static_cast<DWORD>(text.size() - total), &read, nullptr) && read != 0;
            total += read;
        }
    }
    if (!ok) return ReadResult::Unreadable;
    if (text.size() >= 3 && text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);
    // 宿主只写 UTF-8；其他编码可能是手工编辑，保留原文件而不是覆盖。
    // The host only writes UTF-8; other encodings may be hand edits, so keep the file instead of overwriting it.
    return ValidUtf8(text) ? ReadResult::Loaded : ReadResult::Unreadable;
}

bool WriteFileAtomically(const std::wstring& path, const std::string& content) {
    const std::wstring tempPath = path + L".tmp";
    const HANDLE file = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        LogWarn("ModPersistenceStore: failed to create temp file (err=%lu)", GetLastError());
        return false;
    }
    std::size_t total = 0;
    bool ok = true;
    while (total < content.size()) {
        const DWORD req = static_cast<DWORD>(std::min<std::size_t>(content.size() - total, std::numeric_limits<DWORD>::max()));
        DWORD written = 0;
        if (!WriteFile(file, content.data() + total, req, &written, nullptr) || written == 0) { ok = false; break; }
        total += written;
    }
    if (ok) ok = FlushFileBuffers(file) != FALSE;
    CloseHandle(file);
    if (!ok || !MoveFileExW(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        LogWarn("ModPersistenceStore: atomic replace failed (err=%lu)", GetLastError());
        DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}

// 每个模组的 ini 直接用 mod id 作文件名。
// Each mod keeps its settings in an ini file named after the mod id.
std::wstring FileNameFor(const std::string& mod_id) {
    return std::wstring(mod_id.begin(), mod_id.end()) + L".ini";
}

// 模组子目录名与持久化文件同名（去掉 .ini 后缀），使同一个模组的 ini、日志与其它文件同处一层。
// The mod sub folder shares the stored file name without the .ini suffix so one mod's ini, logs and other files live together.
std::wstring FolderFor(const std::string& mod_id) {
    return std::wstring(mod_id.begin(), mod_id.end());
}

}

// 旧布局用 <小写名>~<大小写位图> 编码大小写：位图的每个十六进制位对应四个字符里的大写位置。
// The old layout encoded case as <lowercase>~<bitmap>, where each hex digit marks the uppercase letters of four characters.
std::wstring RestoreLegacyModId(const std::wstring& name) {
    std::wstring stem = name;
    std::wstring extension;
    const std::wstring ini = L".ini";
    if (stem.size() > ini.size() && _wcsicmp(stem.c_str() + stem.size() - ini.size(), ini.c_str()) == 0) {
        extension = stem.substr(stem.size() - ini.size());
        stem.resize(stem.size() - ini.size());
    }
    const std::size_t tilde = stem.find_last_of(L'~');
    if (tilde == std::wstring::npos || tilde == 0 || tilde + 1 == stem.size()) return {};
    const std::wstring bitmap = stem.substr(tilde + 1);
    // 位图长度必须与字符数匹配，否则视为普通名字
    // The bitmap length must match the character count, otherwise the name is taken as is
    if (bitmap.size() != (tilde + 3) / 4) return {};
    std::wstring id = stem.substr(0, tilde);
    for (std::size_t chunk = 0; chunk < bitmap.size(); ++chunk) {
        const wchar_t hex = bitmap[chunk];
        const bool digit = hex >= L'0' && hex <= L'9';
        const wchar_t lower = static_cast<wchar_t>(hex | 0x20);
        const bool letter = lower >= L'a' && lower <= L'f';
        if (!digit && !letter) return {};
        const unsigned bits = digit ? static_cast<unsigned>(hex - L'0') : static_cast<unsigned>(lower - L'a' + 10);
        for (std::size_t j = 0; j < 4; ++j) {
            const std::size_t index = chunk * 4 + j;
            if (index >= id.size()) break;
            if (((bits >> j) & 1u) != 0) id[index] = static_cast<wchar_t>(towupper(id[index]));
        }
    }
    return id + extension;
}


namespace {

// 逐项搬进目标目录：同名项保留目标已有文件，移不动的内容留在原处，绝不删除玩家数据。
// Move entries into the target one by one: keep files that already exist, leave anything that cannot move, and never delete player data.
void MergeDirectory(const std::wstring& from, const std::wstring& to) {
    WIN32_FIND_DATAW entry{};
    const HANDLE found = FindFirstFileW((from + L"\\*").c_str(), &entry);
    if (found == INVALID_HANDLE_VALUE) return;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        const std::wstring source = from + L"\\" + entry.cFileName;
        const std::wstring target = to + L"\\" + entry.cFileName;
        if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        MoveFileW(source.c_str(), target.c_str());
    } while (FindNextFileW(found, &entry));
    FindClose(found);
    // 只在源目录已空时才会成功，残留内容原样保留
    // Only succeeds once the source is empty, so leftovers stay where they are
    RemoveDirectoryW(from.c_str());
}

// 目录内的 ini 与其它文件也带位图后缀，改回原始 mod id 名；目标已存在时两者都保留
// Files inside the folder carry the bitmap too, so they move back to the raw mod id; an existing target keeps both
void NormalizeMaskedEntries(const std::wstring& dir) {
    WIN32_FIND_DATAW entry{};
    const HANDLE found = FindFirstFileW((dir + L"\\*").c_str(), &entry);
    if (found == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> names;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        names.emplace_back(entry.cFileName);
    } while (FindNextFileW(found, &entry));
    FindClose(found);
    for (const auto& name : names) {
        const std::wstring restored = RestoreLegacyModId(name);
        if (restored.empty() || restored == name) continue;
        const std::wstring from = dir + L"\\" + name;
        const std::wstring to = dir + L"\\" + restored;
        if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        MoveFileW(from.c_str(), to.c_str());
    }
}

// 把带位图后缀的旧目录与 ini 改成原始 mod id：能改名就改名，否则逐项合并，目标已有内容一律保留
// Rename bitmap folders and ini files back to the raw mod id: rename when possible, merge otherwise, keeping every existing target
void MigrateMaskedNames(const std::wstring& rootDir) {
    WIN32_FIND_DATAW entry{};
    const HANDLE found = FindFirstFileW((rootDir + L"\\*").c_str(), &entry);
    if (found == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> folders, files;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        auto& bucket = (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0 ? folders : files;
        bucket.emplace_back(entry.cFileName);
    } while (FindNextFileW(found, &entry));
    FindClose(found);
    for (const auto& name : folders) {
        const std::wstring restored = RestoreLegacyModId(name);
        if (restored.empty() || restored == name) continue;
        const std::wstring from = rootDir + L"\\" + name;
        const std::wstring to = rootDir + L"\\" + restored;
        if (!MoveFileW(from.c_str(), to.c_str())) {
            if (GetFileAttributesW(to.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            MergeDirectory(from, to);
        }
        NormalizeMaskedEntries(to);
    }
    for (const auto& name : files) {
        const std::wstring restored = RestoreLegacyModId(name);
        if (restored.empty() || restored == name) continue;
        const std::wstring from = rootDir + L"\\" + name;
        const std::wstring to = rootDir + L"\\" + restored;
        if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        MoveFileW(from.c_str(), to.c_str());
    }
}

// 迁移旧布局：<module>.mods\<名称>.ini 搬进 <module>\<名称>\<名称>.ini，位图后缀同时还原
// Migrate the legacy layout: move <module>.mods\<name>.ini into <module>\<name>\<name>.ini and restore the bitmap suffix
void MigrateLegacyModsDirectory(const std::wstring& rootDir) {
    const std::wstring legacyRoot = rootDir + L".mods";
    WIN32_FIND_DATAW entry{};
    const HANDLE found = FindFirstFileW((legacyRoot + L"\\*.ini").c_str(), &entry);
    if (found == INVALID_HANDLE_VALUE) return;
    do {
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        std::wstring fileName = entry.cFileName;
        const std::wstring restored = RestoreLegacyModId(fileName);
        if (!restored.empty()) fileName = restored;
        const std::wstring suffix = L".ini";
        if (fileName.size() <= suffix.size()) continue;
        fileName.resize(fileName.size() - suffix.size());
        const std::wstring targetDir = rootDir + L"\\" + fileName;
        if (!EnsureNestedDirectory(targetDir)) continue;
        const std::wstring to = targetDir + L"\\" + fileName + suffix;
        // 目标已存在时不覆盖玩家已有设置
        // Do not overwrite existing player settings when the target is already present
        if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
        MoveFileW((legacyRoot + L"\\" + entry.cFileName).c_str(), to.c_str());
    } while (FindNextFileW(found, &entry));
    FindClose(found);
}

// 新文件优先；更早的布局把 ini 直接放在根目录，仍按文件名大小写精确核对后读取
// Prefer the current file; the earliest layout kept the ini at the root, still read after an exact filename-case check
ReadResult ReadModFile(const std::wstring& directory, const std::string& mod_id, std::string& text) {
    const auto result = ReadStoredFile(directory + L"\\" + FolderFor(mod_id) + L"\\" + FileNameFor(mod_id), text);
    if (result != ReadResult::Missing) return result;
    const std::wstring legacyName = FileNameFor(mod_id);
    const std::wstring candidate = directory + L"\\" + legacyName;
    WIN32_FIND_DATAW found{};
    const HANDLE search = FindFirstFileW(candidate.c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        return (error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND) ? ReadResult::Missing : ReadResult::Unreadable;
    }
    FindClose(search);
    if (legacyName != found.cFileName) return ReadResult::Missing;
    return ReadStoredFile(candidate, text);
}

std::wstring DefaultDirectory() {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
        reinterpret_cast<LPCWSTR>(&DefaultDirectory), &module)) return {};
    std::array<wchar_t, 32768> buffer{};
    const DWORD len = GetModuleFileNameW(module, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (len == 0 || len >= buffer.size()) return {};
    std::wstring base(buffer.data(), len);
    const auto sep = base.find_last_of(L"\\/");
    const auto dot = base.find_last_of(L'.');
    if (dot != std::wstring::npos && (sep == std::wstring::npos || dot > sep)) base.resize(dot);
    // 首次使用时整理旧目录，并把旧设置搬进以 mod ID 命名的目录。
    // On first use, normalize legacy folders and move old settings into folders named after mod IDs.
    static const bool migrated = (MigrateMaskedNames(base), MigrateLegacyModsDirectory(base), true);
    (void)migrated;
    return base;
}

int Hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

} // namespace

struct ModPersistenceStore::CachedFile {
    ReadResult state = ReadResult::Missing;
    StoredDocument doc;
};

ModPersistenceStore& ModPersistenceStore::Instance() {
    static ModPersistenceStore s_instance;
    return s_instance;
}

void ModPersistenceStore::SetDirectory(std::wstring directory) {
    std::lock_guard lock(m_mutex);
    m_directory = std::move(directory);
    m_cache.clear();
}

std::wstring ModPersistenceStore::GetDirectory() const {
    std::lock_guard lock(m_mutex);
    return m_directory.empty() ? DefaultDirectory() : m_directory;
}

std::wstring ModPersistenceStore::PathFor(const std::string& mod_id) const {
    const auto dir = GetDirectory();
    return dir.empty() ? std::wstring{} : dir + L"\\" + FolderFor(mod_id) + L"\\" + FileNameFor(mod_id);
}

void ModPersistenceStore::Clear() {
    { std::lock_guard lock(m_enabled_mutex); m_enabled.clear(); }
    std::lock_guard lock(m_mutex);
    m_cache.clear();
}

bool ModPersistenceStore::Enable(const std::string& mod_id, std::uint32_t flags) {
    if (!SafeModId(mod_id) || flags != CRIMSON_HOST_PERSISTENCE_DEFAULT) return false;
    // 在调用方线程预读文件，之后页签加载只访问内存缓存。
    // Pre-read the file on the caller's thread so later tab loads only touch the memory cache.
    std::lock_guard lock(m_mutex);
    if (IsEnabled(mod_id)) return true;
    m_cache.erase(mod_id);
    LoadLocked(mod_id);
    {
        std::lock_guard enabledLock(m_enabled_mutex);
        m_enabled.insert(mod_id);
    }
    return true;
}

bool ModPersistenceStore::IsEnabled(const std::string& mod_id) const {
    std::lock_guard lock(m_enabled_mutex);
    return m_enabled.contains(mod_id);
}

ModPersistenceStore::CachedFile& ModPersistenceStore::LoadLocked(const std::string& mod_id) {
    auto& slot = m_cache[mod_id];
    if (slot) return *slot;
    slot = std::make_shared<CachedFile>();
    const auto dir = m_directory.empty() ? DefaultDirectory() : m_directory;
    if (dir.empty()) return *slot;
    std::string text;
    slot->state = ReadModFile(dir, mod_id, text);
    if (slot->state == ReadResult::Loaded) slot->doc.Parse(text);
    else if (slot->state == ReadResult::Unreadable)
        LogWarn("ModPersistenceStore: stored settings for '%s' are unreadable and will not be overwritten", mod_id.c_str());
    return *slot;
}

bool ModPersistenceStore::GetValue(const std::string& mod_id, const std::string& tab_key, const std::string& item_key,
                                   OwnedSettingValue& out) {
    out = {};
    if (!SafeModId(mod_id)) return false;
    std::lock_guard lock(m_mutex);
    const auto& file = LoadLocked(mod_id);
    if (file.state != ReadResult::Loaded) return false;
    const auto* text = file.doc.Find(tab_key, item_key);
    if (!text || !DecodeValue(*text, out)) { out = {}; return false; }
    return true;
}

std::unordered_map<std::string, OwnedSettingValue> ModPersistenceStore::GetTabValues(const std::string& mod_id,
                                                                                     const std::string& tab_key) {
    std::unordered_map<std::string, OwnedSettingValue> values;
    if (!SafeModId(mod_id)) return values;
    std::lock_guard lock(m_mutex);
    const auto& file = LoadLocked(mod_id);
    if (file.state != ReadResult::Loaded) return values;
    for (const auto& line : file.doc.lines) {
        OwnedSettingValue value;
        if (line.kind == StoredLine::Kind::KeyValue && line.section == tab_key && !values.contains(line.key) &&
            DecodeValue(line.value, value)) values.emplace(line.key, std::move(value));
    }
    return values;
}

bool ModPersistenceStore::Save(const std::string& mod_id, const std::vector<StoredEntry>& entries,
                               const std::vector<std::string>& cleared_tabs) {
    if (!SafeModId(mod_id)) return false;
    std::lock_guard lock(m_mutex);
    const auto dir = m_directory.empty() ? DefaultDirectory() : m_directory;
    if (dir.empty()) return false;
    const auto modDir = dir + L"\\" + FolderFor(mod_id);
    const auto path = modDir + L"\\" + FileNameFor(mod_id);
    // 保存前重新读取磁盘，合并期间被外部修改的键也能保留。
    // Re-read the disk before saving so keys edited externally in the meantime are preserved.
    std::string text;
    const auto state = ReadModFile(dir, mod_id, text);
    if (state == ReadResult::Unreadable) {
        LogError("ModPersistenceStore: refusing to overwrite unreadable stored settings for '%s'", mod_id.c_str());
        auto& slot = m_cache[mod_id];
        if (!slot) slot = std::make_shared<CachedFile>();
        slot->state = ReadResult::Unreadable;
        return false;
    }
    StoredDocument doc;
    if (state == ReadResult::Loaded) doc.Parse(text);
    else if (entries.empty()) return true;
    else doc.lines.push_back({StoredLine::Kind::Raw, "; Crimson Mod Menu stored settings for " + mod_id +
        " (b: bool, i: int, f: float, s: text, c: RRGGBBAA)", {}, {}, {}});
    for (const auto& tab : cleared_tabs) doc.EraseSection(tab);
    for (const auto& entry : entries) {
        if (entry.value.type == CRIMSON_VALUE_NONE) continue;
        if (!SafeIniName(entry.tab_key) || !SafeIniName(entry.item_key)) {
            LogWarn("ModPersistenceStore: refusing '%s/%s' for '%s' (key not storable)",
                    entry.tab_key.c_str(), entry.item_key.c_str(), mod_id.c_str());
            return false;
        }
        doc.Set(entry.tab_key, entry.item_key, EncodeValue(entry.value));
    }
    if (!EnsureNestedDirectory(modDir)) {
        LogWarn("ModPersistenceStore: cannot create settings folder (err=%lu)", GetLastError());
        return false;
    }
    const auto content = doc.Serialize();
    // 写入也遵守读取上限，避免本次保存产生下次无法读取的文件。
    // Apply the read limit to writes too so a successful save cannot create an unreadable file.
    if (content.size() > kMaxStoredFileBytes || !WriteFileAtomically(path, content)) return false;
    auto cached = std::make_shared<CachedFile>();
    cached->state = ReadResult::Loaded;
    cached->doc = std::move(doc);
    m_cache[mod_id] = std::move(cached);
    return true;
}

std::string ModPersistenceStore::EncodeValue(const OwnedSettingValue& value) {
    char buffer[64]{};
    switch (value.type) {
    case CRIMSON_VALUE_BOOL: return value.bool_val ? "b:1" : "b:0";
    case CRIMSON_VALUE_INT: {
        const auto r = std::to_chars(buffer, buffer + sizeof(buffer), value.int_val);
        return "i:" + std::string(buffer, r.ptr);
    }
    case CRIMSON_VALUE_FLOAT: {
        // 最短往返表示，重新读取得到完全相同的浮点数。
        // Shortest round-trip form, so reading it back yields the identical float.
        const auto r = std::to_chars(buffer, buffer + sizeof(buffer), value.float_val);
        return "f:" + std::string(buffer, r.ptr);
    }
    case CRIMSON_VALUE_COLOR:
        std::snprintf(buffer, sizeof(buffer), "c:%02X%02X%02X%02X", value.color_val.r, value.color_val.g,
                      value.color_val.b, value.color_val.a);
        return buffer;
    case CRIMSON_VALUE_STRING: {
        // 控制字符、反斜杠和末尾空格转义；非法 UTF-8 字节也转义，保证文件始终是有效 UTF-8。
        // Escape control characters, backslashes and a trailing space; invalid UTF-8 bytes are escaped too so the file stays valid UTF-8.
        const auto& s = value.str_val;
        const bool escapeHigh = !ValidUtf8(s);
        std::string out = "s:";
        for (std::size_t i = 0; i < s.size(); ++i) {
            const auto c = static_cast<unsigned char>(s[i]);
            if (c == '\\') out += "\\\\";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else if (c == '\t') out += "\\t";
            else if (c < 0x20 || c == 0x7F || (c >= 0x80 && escapeHigh) || (c == ' ' && i + 1 == s.size())) {
                std::snprintf(buffer, sizeof(buffer), "\\x%02X", c);
                out += buffer;
            } else out += static_cast<char>(c);
        }
        return out;
    }
    default: return {};
    }
}

bool ModPersistenceStore::DecodeValue(std::string_view text, OwnedSettingValue& out) {
    out = {};
    if (text.size() < 2 || text[1] != ':') return false;
    const auto body = text.substr(2);
    switch (text[0]) {
    case 'b':
        if (body != "0" && body != "1") return false;
        out.type = CRIMSON_VALUE_BOOL;
        out.bool_val = body == "1";
        return true;
    case 'i':
        if (!Number(body, out.int_val)) return false;
        out.type = CRIMSON_VALUE_INT;
        return true;
    case 'f':
        if (!Number(body, out.float_val)) return false;
        out.type = CRIMSON_VALUE_FLOAT;
        return true;
    case 'c': {
        if (body.size() != 8) return false;
        std::uint8_t parts[4]{};
        for (int i = 0; i < 4; ++i) {
            const int hi = Hex(body[i * 2]), lo = Hex(body[i * 2 + 1]);
            if (hi < 0 || lo < 0) return false;
            parts[i] = static_cast<std::uint8_t>(hi * 16 + lo);
        }
        out.type = CRIMSON_VALUE_COLOR;
        out.color_val = {parts[0], parts[1], parts[2], parts[3]};
        return true;
    }
    case 's': {
        std::string value;
        value.reserve(body.size());
        for (std::size_t i = 0; i < body.size(); ++i) {
            if (body[i] != '\\') { value += body[i]; continue; }
            if (++i == body.size()) return false;
            switch (body[i]) {
            case '\\': value += '\\'; break;
            case 'n': value += '\n'; break;
            case 'r': value += '\r'; break;
            case 't': value += '\t'; break;
            case 'x': {
                const int hi = i + 1 < body.size() ? Hex(body[i + 1]) : -1;
                const int lo = i + 2 < body.size() ? Hex(body[i + 2]) : -1;
                if (hi < 0 || lo < 0) return false;
                value += static_cast<char>(hi * 16 + lo);
                i += 2;
                break;
            }
            default: return false;
            }
        }
        // 嵌入的空字符无法经由 C 字符串传给模组。
        // Embedded NUL characters cannot reach the mod through C strings.
        if (value.find('\0') != std::string::npos) return false;
        out.type = CRIMSON_VALUE_STRING;
        out.str_val = std::move(value);
        return true;
    }
    default: return false;
    }
}

namespace {

// UTF-8 相对路径转宽字符，失败返回空串
// Widen a UTF-8 relative path, returning an empty string on failure
std::wstring WidenRelative(const char* relative) {
    if (!relative || !*relative) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, relative, -1, nullptr, 0);
    if (size <= 1) return {};
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, relative, -1, wide.data(), size) <= 0) return {};
    wide.resize(static_cast<std::size_t>(size - 1));
    return wide;
}

// 逐段创建目录，绝对路径与上跳段已在调用前拒绝
// Create directories segment by segment; absolute paths and parent segments are rejected by the caller
bool EnsureNestedDirectory(const std::wstring& path) {
    std::wstring current;
    for (std::size_t i = 0; i < path.size(); ++i) {
        current.push_back(path[i]);
        const bool last = (i + 1 == path.size());
        if (!last && path[i] != L'\\' && path[i] != L'/') continue;
        const auto trimmed = current.find_last_not_of(L"\\/");
        if (trimmed == std::wstring::npos) continue;
        const std::wstring segment = current.substr(0, trimmed + 1);
        if (segment.size() == 2 && segment[1] == L':') continue;
        if (!CreateDirectoryW(segment.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) return false;
        const DWORD attributes = GetFileAttributesW(segment.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY)) return false;
    }
    return true;
}

} // namespace

// 返回模组数据目录，目录不存在时创建
// Return the mod data folder, creating it when missing
bool ModDataDirectoryPath(const std::string& mod_id, std::wstring* out_dir) {
    if (!out_dir || !SafeModId(mod_id)) return false;
    const std::wstring root = DefaultDirectory();
    if (root.empty()) return false;
    const std::wstring dir = root + L"\\" + FolderFor(mod_id);
    if (!EnsureNestedDirectory(dir)) return false;
    *out_dir = dir;
    return true;
}

namespace {

// 在指定托管目录内解析相对路径，拒绝绝对路径、盘符与 .. 段
// Resolve a relative path inside the given managed folder, rejecting absolute paths, drive letters and parent segments
bool ResolveManagedRelative(const std::wstring& dir, const char* relative, std::wstring* out_path) {
    if (!out_path || dir.empty()) return false;
    const std::wstring rel = WidenRelative(relative);
    if (rel.empty()) return false;
    if (rel[0] == L'\\' || rel[0] == L'/') return false;
    if (rel.size() > 1 && rel[1] == L':') return false;
    static const std::wstring kParent = L"..";
    if (rel.find(kParent) != std::wstring::npos) return false;
    std::wstring path = dir + L"\\" + rel;
    const auto separator = path.find_last_of(L"\\/");
    if (separator != std::wstring::npos && !EnsureNestedDirectory(path.substr(0, separator))) return false;
    *out_path = std::move(path);
    return true;
}

} // namespace

bool ModFilePath(const std::string& mod_id, const char* relative, std::wstring* out_path) {
    std::wstring dir;
    if (!ModDataDirectoryPath(mod_id, &dir)) return false;
    return ResolveManagedRelative(dir, relative, out_path);
}

// 在命名空间内打开文件，mode 位含义与 CrimsonFileMode 一致
// Open a file inside the namespace, with mode bits matching CrimsonFileMode
void* ModFileOpen(const std::string& mod_id, const char* relative, std::uint32_t mode) {
    std::wstring path;
    if (!ModFilePath(mod_id, relative, &path)) return nullptr;
    const bool read = (mode & 1u) != 0;
    const bool write = (mode & 2u) != 0;
    const bool append = (mode & 4u) != 0;
    const bool create = (mode & 8u) != 0;
    const bool truncate = (mode & 16u) != 0;
    DWORD access = 0;
    if (read) access |= GENERIC_READ;
    if (write || append || truncate) access |= GENERIC_WRITE;
    if (access == 0) access = GENERIC_READ;
    DWORD disposition = OPEN_EXISTING;
    if (truncate) disposition = CREATE_ALWAYS;
    else if (create) disposition = OPEN_ALWAYS;
    const DWORD share = (write || append || truncate) ? FILE_SHARE_READ : (FILE_SHARE_READ | FILE_SHARE_WRITE);
    const HANDLE handle = CreateFileW(path.c_str(), access, share, nullptr, disposition, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) return nullptr;
    if (append) {
        LARGE_INTEGER end{};
        if (!SetFilePointerEx(handle, end, nullptr, FILE_END)) {
            CloseHandle(handle);
            return nullptr;
        }
    }
    return static_cast<void*>(handle);
}

// 同卷原子替换，目标已存在时整体替换而不是原地改写
// Atomic replace on the same volume so an existing target is swapped whole instead of rewritten in place
bool ModFileReplace(const std::string& mod_id, const char* temporary_relative, const char* target_relative) {
    std::wstring from;
    std::wstring to;
    if (!ModFilePath(mod_id, temporary_relative, &from) || !ModFilePath(mod_id, target_relative, &to)) return false;
    return MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}

// 删除命名空间内的文件，文件本就不存在也算成功
// Delete a file inside the namespace, treating an already missing file as success
bool ModFileDelete(const std::string& mod_id, const char* relative) {
    std::wstring path;
    if (!ModFilePath(mod_id, relative, &path)) return false;
    if (DeleteFileW(path.c_str())) return true;
    return GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND;
}

// 把玩家目录下的旧文件导入命名空间，overwrite 为 0 时保留已有目标
// Import a legacy file from the player folder into the namespace, keeping an existing target when overwrite is 0
bool ModFileImportLegacy(const std::string& mod_id, const char* source_path, const char* target_relative, bool overwrite) {
    const std::wstring source = WidenRelative(source_path);
    if (source.empty()) return false;
    std::wstring target;
    if (!ModFilePath(mod_id, target_relative, &target)) return false;
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (!overwrite) return true;
        return CopyFileW(source.c_str(), target.c_str(), FALSE) != 0;
    }
    return CopyFileW(source.c_str(), target.c_str(), TRUE) != 0;
}

// 宿主自身文件托管：目录名固定为宿主模块名，与各模组目录并列，宿主因此和自己注册的模组走同一套接口
// Host file hosting: the folder is named after the host module and sits beside mod folders, so the host uses the same interface as the mods it registers
namespace {

// 宿主托管目录，不存在时创建
// The host managed folder, created when missing
bool HostFolderPath(std::wstring* out_dir) {
    if (!out_dir) return false;
    const std::wstring root = DefaultDirectory();
    if (root.empty()) return false;
    const std::wstring dir = root + L"\\" + kHostModWide;
    if (!EnsureNestedDirectory(dir)) return false;
    *out_dir = dir;
    return true;
}

} // namespace

bool HostManagedFolderPath(std::wstring* out_dir) {
    return HostFolderPath(out_dir);
}

bool HostManagedFilePath(const char* relative, std::wstring* out_path) {
    std::wstring dir;
    if (!HostFolderPath(&dir)) return false;
    return ResolveManagedRelative(dir, relative, out_path);
}

// 把旧位置的宿主文件搬进托管目录；目标已存在时保留现有文件并返回成功，源文件成功搬移后删除
// Move a host file from the old location into the managed folder, keeping an existing target and deleting the source after a successful move
bool HostManagedImportLegacy(const char* source_path, const char* target_relative, bool overwrite) {
    const std::wstring source = WidenRelative(source_path);
    if (source.empty()) return false;
    std::wstring target;
    if (!HostManagedFilePath(target_relative, &target)) return false;
    if (GetFileAttributesW(target.c_str()) != INVALID_FILE_ATTRIBUTES) {
        if (!overwrite) return true;
        if (!CopyFileW(source.c_str(), target.c_str(), FALSE)) return false;
        DeleteFileW(source.c_str());
        return true;
    }
    if (!CopyFileW(source.c_str(), target.c_str(), TRUE)) return false;
    DeleteFileW(source.c_str());
    return true;
}

} // namespace cmm
