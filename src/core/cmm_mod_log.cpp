// 宿主托管的模组日志实现：按 <host>.logs/<mod_id>/<mod_id>-<timestamp>.log 落盘，支持自定义保留数量与异步写盘
// Host-managed mod log implementation: writes to <host>.logs/<mod_id>/<mod_id>-<timestamp>.log with configurable retention and async I/O
#include "cmm_mod_log.h"
#include "cmm_log.h"
#include "../mod_discovery/cmm_control_values.h"
#include "../mod_discovery/cmm_registry.h"

#include <windows.h>

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace cmm {
namespace {

// 单条消息最大字节数，避免恶意或异常日志占满队列内存
// Maximum bytes per log message to prevent unbounded queue memory growth
constexpr std::size_t kMaxModLogMessageBytes = 8192;
// 分类/自定义类型标签最大字节数
// Maximum bytes per category or custom log type tag
constexpr std::size_t kMaxModLogCategoryBytes = 64;
// 异步队列上限，超出时丢弃新条目并统计丢弃计数，确保不阻塞游戏线程
// Async queue cap; overflow drops new lines and tracks drop counts so game threads never block
constexpr std::size_t kMaxQueuedModLogLines = 2048;

// 合法日志标志位掩码
// Mask of valid managed log flags
constexpr std::uint32_t kValidModLogFlags =
    CRIMSON_MOD_LOG_MIRROR_HOST | CRIMSON_MOD_LOG_FLUSH_IMMEDIATELY;

// 将日志等级转换为与宿主一致的文本标签
// Convert a log level into the host-matching text label
const char* LevelTag(CrimsonLogLevel level) {
    switch (level) {
        case CRIMSON_LOG_TRACE: return "TRACE";
        case CRIMSON_LOG_DEBUG: return "DEBUG";
        case CRIMSON_LOG_INFO:  return "INFO";
        case CRIMSON_LOG_WARN:  return "WARN";
        case CRIMSON_LOG_ERROR: return "ERROR";
        default:                return "INFO";
    }
}

// 格式化当前 UTC 时间戳，与 cmm_log.cpp 的 [YYYY-MM-DDTHH:MM:SS.mmmZ] 完全一致
// Format the current UTC timestamp identically to cmm_log.cpp ([YYYY-MM-DDTHH:MM:SS.mmmZ])
std::string FormatUtcTimestamp() {
    SYSTEMTIME st{};
    GetSystemTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

// 生成与宿主一致的会话时间戳文件名后缀：YYYYMMDD-HHMMSS-mmm
// Build the host-matching session timestamp suffix: YYYYMMDD-HHMMSS-mmm
std::wstring FormatSessionStamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[32]{};
    std::swprintf(buf, sizeof(buf) / sizeof(buf[0]), L"%04u%02u%02u-%02u%02u%02u-%03u",
                  st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

// ASCII/UTF-8 转宽字符（仅用于路径与模组 ID）
// Convert UTF-8 to wide string (used for paths and mod IDs)
std::wstring Utf8ToWide(const std::string& text) {
    if (text.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}

// 宽字符路径转 UTF-8
// Convert a wide path string to UTF-8
std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}

// 递归创建目录（仅处理项目内/宿主目录下的相对层级）
// Recursively create directories along the target path
bool EnsureDirectoryExists(const std::wstring& dir) {
    if (dir.empty()) return false;
    DWORD attr = GetFileAttributesW(dir.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY) != 0) return true;
    const std::size_t slash = dir.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 0) {
        const std::wstring parent = dir.substr(0, slash);
        if (parent.size() > 2 || (parent.size() == 2 && parent[1] != L':')) {
            EnsureDirectoryExists(parent);
        }
    }
    if (CreateDirectoryW(dir.c_str(), nullptr)) return true;
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

// 迁移旧布局：<module>.logs\<模组>\* 搬进 <module>\<模组>\，目标已存在则跳过，失败保留旧文件
// Migrate the legacy layout: move <module>.logs\<mod>\* into <module>\<mod>\ and skip existing targets, keeping legacy files when a move fails
void MigrateLegacyLogDirectory(const std::wstring& rootDir) {
    const std::wstring legacyRoot = rootDir + L".logs";
    WIN32_FIND_DATAW entry{};
    const HANDLE mods = FindFirstFileW((legacyRoot + L"\\*").c_str(), &entry);
    if (mods == INVALID_HANDLE_VALUE) return;
    do {
        if ((entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0) continue;
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        const std::wstring targetDir = rootDir + L"\\" + entry.cFileName;
        EnsureDirectoryExists(targetDir);
        WIN32_FIND_DATAW file{};
        const std::wstring files = legacyRoot + L"\\" + entry.cFileName + L"\\*";
        const HANDLE found = FindFirstFileW(files.c_str(), &file);
        if (found == INVALID_HANDLE_VALUE) continue;
        do {
            if ((file.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
            const std::wstring from = legacyRoot + L"\\" + entry.cFileName + L"\\" + file.cFileName;
            const std::wstring to = targetDir + L"\\" + file.cFileName;
            // 目标已存在时不覆盖玩家已有日志
            // Do not overwrite an existing player log when the target is already present
            if (GetFileAttributesW(to.c_str()) != INVALID_FILE_ATTRIBUTES) continue;
            MoveFileW(from.c_str(), to.c_str());
        } while (FindNextFileW(found, &file));
        FindClose(found);
    } while (FindNextFileW(mods, &entry));
    FindClose(mods);
}

// 计算默认托管日志根目录：<host_module_without_ext>，每个模组在其下拥有独立子目录
// Compute the default managed log root directory: <host_module_without_ext>, where each mod owns its own sub folder
std::wstring DefaultManagedLogRoot() {
    HMODULE self = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&DefaultManagedLogRoot), &self);
    std::wstring modulePath(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(self, modulePath.data(), static_cast<DWORD>(modulePath.size()));
        if (len == 0) return L"CrimsonModMenu";
        if (len < modulePath.size() - 1) {
            modulePath.resize(len);
            break;
        }
        modulePath.resize(modulePath.size() * 2);
    }
    const std::size_t slash = modulePath.find_last_of(L"\\/");
    const std::size_t dot = modulePath.find_last_of(L'.');
    if (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash)) {
        modulePath.resize(dot);
    }
    // 首次使用时把旧 CrimsonModMenu.logs 里的日志搬进新的模组目录
    // Move legacy CrimsonModMenu.logs content into the new per-mod folders on first use
    static const bool migrated = (MigrateLegacyLogDirectory(modulePath), true);
    (void)migrated;
    return modulePath;
}

// 清理指定模组目录下超出保留上限的旧日志文件（按文件名降序保留最新 keepExisting 份）
// Prune old log files in the mod directory beyond the retention limit (descending by name, keeping keepExisting newest)
void PruneModLogFiles(const std::wstring& modDir, const std::wstring& modPrefix,
                      const std::wstring& keepPath, std::uint32_t maxFiles) {
    if (maxFiles == 0) return;
    const std::wstring pattern = modDir + L"\\" + modPrefix + L"-*.log";
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW(pattern.c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> files;
    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) continue;
        files.push_back(modDir + L"\\" + fd.cFileName);
    } while (FindNextFileW(find, &fd));
    FindClose(find);

    // 按完整路径降序排列（时间戳后缀保证字典序即时间序）
    // Sort descending by path (timestamp suffix guarantees lexicographical order equals chronological order)
    std::sort(files.begin(), files.end(), std::greater<std::wstring>());

    // 保留当前文件与最新的 (maxFiles - 1) 份旧文件
    // Keep the active file plus the newest (maxFiles - 1) older files
    std::uint32_t kept = keepPath.empty() ? 0u : 1u;
    for (const auto& path : files) {
        if (!keepPath.empty() && _wcsicmp(path.c_str(), keepPath.c_str()) == 0) continue;
        if (kept < maxFiles) {
            ++kept;
        } else {
            DeleteFileW(path.c_str());
        }
    }
}

// 规范化自定义分类标签：移除换行与方括号，避免破坏日志行结构
// Sanitize custom category tag: strip newlines and brackets so log line structure stays intact
std::string SanitizeCategory(const char* category) {
    if (!category || !category[0]) return {};
    std::string out;
    out.reserve(32);
    for (const char* p = category; *p && out.size() < kMaxModLogCategoryBytes; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        if (c < 0x20 || c == '[' || c == ']') continue;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

// 规范化消息文本：将内部换行替换为转义或空格，保证单条日志占一行
// Sanitize message text: normalize embedded line breaks so each log entry occupies one line
std::string SanitizeMessage(const char* message) {
    if (!message) return {};
    const std::size_t rawLen = strnlen(message, kMaxModLogMessageBytes);
    std::string out;
    out.reserve(rawLen);
    for (std::size_t i = 0; i < rawLen; ++i) {
        const char c = message[i];
        if (c == '\r') continue;
        if (c == '\n') {
            out += "\\n";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

// 单个模组的托管日志状态
// Per-mod managed log state
struct ModLogChannel {
    std::string mod_id;
    std::uint32_t max_files = ModLogStore::kDefaultMaxFiles;
    CrimsonLogLevel min_level = CRIMSON_LOG_TRACE;
    std::uint32_t flags = 0;
    std::wstring file_path;
    HANDLE file_handle = INVALID_HANDLE_VALUE;
    std::uint64_t dropped_lines = 0;
    bool opened = false;
};

// 异步队列中的待写项
// Queued write item in the async log queue
struct QueuedModLogEntry {
    std::string mod_id;
    std::string formatted_line;
    bool flush_now = false;
};

// 内部存储状态（全局唯一）
// Internal store state (process-wide singleton)
struct ModLogStoreState {
    std::mutex mutex;
    std::condition_variable cv;
    std::condition_variable flush_cv;
    std::wstring custom_root_dir;
    std::unordered_map<std::string, ModLogChannel> channels;
    std::deque<QueuedModLogEntry> queue;
    std::thread worker;
    bool worker_started = false;
    bool stopping = false;
    std::uint64_t processed_seq = 0;
    std::uint64_t enqueued_seq = 0;

    std::wstring ResolveRootDirLocked() const {
        return custom_root_dir.empty() ? DefaultManagedLogRoot() : custom_root_dir;
    }

    // 为频道打开会话日志文件并执行旧日志轮转清理（需在持锁或写线程中调用）
    // Open a session log file for a channel and prune old files (called under lock or on writer)
    bool EnsureChannelOpenedLocked(ModLogChannel& ch) {
        if (ch.opened && ch.file_handle != INVALID_HANDLE_VALUE) return true;
        const std::wstring rootDir = ResolveRootDirLocked();
        const std::wstring modWide = Utf8ToWide(ch.mod_id);
        const std::wstring modDir = rootDir + L"\\" + modWide;
        if (!EnsureDirectoryExists(modDir)) return false;

        // 同毫秒内重复创建时附加递增序号避免冲突
        // Append an incrementing suffix if created within the same millisecond to avoid collisions
        const std::wstring stamp = FormatSessionStamp();
        HANDLE handle = INVALID_HANDLE_VALUE;
        std::wstring chosenPath;
        for (unsigned attempt = 0; attempt < 100; ++attempt) {
            std::wstring candidate = modDir + L"\\" + modWide + L"-" + stamp;
            if (attempt > 0) {
                candidate += L"-" + std::to_wstring(attempt);
            }
            candidate += L".log";
            handle = CreateFileW(candidate.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (handle != INVALID_HANDLE_VALUE) {
                chosenPath = std::move(candidate);
                break;
            }
            if (GetLastError() != ERROR_FILE_EXISTS) break;
        }
        if (handle == INVALID_HANDLE_VALUE) return false;

        ch.file_handle = handle;
        ch.file_path = chosenPath;
        ch.opened = true;
        PruneModLogFiles(modDir, modWide, chosenPath, ch.max_files);
        return true;
    }

    void CloseChannelLocked(ModLogChannel& ch) {
        if (ch.file_handle != INVALID_HANDLE_VALUE) {
            FlushFileBuffers(ch.file_handle);
            CloseHandle(ch.file_handle);
            ch.file_handle = INVALID_HANDLE_VALUE;
        }
        ch.opened = false;
    }

    void EnsureWorkerLocked() {
        if (worker_started || stopping) return;
        worker_started = true;
        worker = std::thread([this] { WorkerLoop(); });
    }

    void WorkerLoop() {
        for (;;) {
            QueuedModLogEntry entry;
            {
                std::unique_lock<std::mutex> lock(mutex);
                cv.wait(lock, [&] { return stopping || !queue.empty(); });
                if (queue.empty()) {
                    if (stopping) break;
                    continue;
                }
                entry = std::move(queue.front());
                queue.pop_front();
                auto it = channels.find(entry.mod_id);
                if (it != channels.end()) {
                    if (EnsureChannelOpenedLocked(it->second) && it->second.file_handle != INVALID_HANDLE_VALUE) {
                        DWORD written = 0;
                        WriteFile(it->second.file_handle, entry.formatted_line.data(),
                                  static_cast<DWORD>(entry.formatted_line.size()), &written, nullptr);
                        if (entry.flush_now) {
                            FlushFileBuffers(it->second.file_handle);
                        }
                    }
                }
                ++processed_seq;
                if (queue.empty()) {
                    flush_cv.notify_all();
                }
            }
        }
        // 退出前刷盘并关闭所有打开的句柄
        // Flush and close all open handles before exiting
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [_, ch] : channels) {
            CloseChannelLocked(ch);
        }
        flush_cv.notify_all();
    }

    ~ModLogStoreState() {
        std::thread toJoin;
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
            cv.notify_all();
            if (worker_started && worker.joinable()) {
                toJoin = std::move(worker);
                worker_started = false;
            }
        }
        if (toJoin.joinable()) toJoin.join();
        std::lock_guard<std::mutex> lock(mutex);
        for (auto& [_, ch] : channels) {
            CloseChannelLocked(ch);
        }
        channels.clear();
        queue.clear();
    }
};

ModLogStoreState& State() {
    static ModLogStoreState s;
    return s;
}

} // namespace

ModLogStore& ModLogStore::Instance() {
    static ModLogStore instance;
    return instance;
}

ModLogStore::~ModLogStore() = default;

void ModLogStore::SetDirectory(const std::wstring& root_dir) {
    auto& st = State();
    // 先刷空当前队列，再切换目录并关闭旧句柄
    // Drain the current queue before switching directories and closing old handles
    {
        std::unique_lock<std::mutex> lock(st.mutex);
        const std::uint64_t target = st.enqueued_seq;
        if (st.worker_started) {
            st.flush_cv.wait(lock, [&] { return st.processed_seq >= target || st.stopping; });
        }
        for (auto& [_, ch] : st.channels) {
            st.CloseChannelLocked(ch);
            ch.file_path.clear();
        }
        st.channels.clear();
        st.custom_root_dir = root_dir;
        st.stopping = false;
    }
}

bool ModLogStore::Configure(const char* mod_id, const CrimsonModLogConfig* config) {
    if (!mod_id || !SafeModId(mod_id)) return false;
    std::uint32_t maxFiles = kDefaultMaxFiles;
    CrimsonLogLevel minLevel = CRIMSON_LOG_TRACE;
    std::uint32_t flags = 0;
    if (config) {
        if (config->struct_size != sizeof(CrimsonModLogConfig)) return false;
        if ((config->flags & ~kValidModLogFlags) != 0) return false;
        if (config->max_files > kMaxAllowedFiles) return false;
        maxFiles = config->max_files == 0 ? kDefaultMaxFiles : config->max_files;
        if (config->min_level < CRIMSON_LOG_TRACE || config->min_level > CRIMSON_LOG_ERROR) return false;
        minLevel = config->min_level;
        flags = config->flags;
    }

    auto& st = State();
    std::lock_guard<std::mutex> lock(st.mutex);
    if (st.stopping) return false;
    auto& ch = st.channels[mod_id];
    ch.mod_id = mod_id;
    ch.max_files = maxFiles;
    ch.min_level = minLevel;
    ch.flags = flags;
    // 若日志文件已打开，立即按新的保留数量裁剪多余旧文件
    // If the log file is already open, immediately prune excess old files under the new retention limit
    if (ch.opened && !ch.file_path.empty()) {
        const std::wstring rootDir = st.ResolveRootDirLocked();
        const std::wstring modWide = Utf8ToWide(ch.mod_id);
        PruneModLogFiles(rootDir + L"\\" + modWide, modWide, ch.file_path, ch.max_files);
    }
    return true;
}

bool ModLogStore::Log(const char* mod_id, CrimsonLogLevel level,
                      const char* category_utf8, const char* message_utf8) {
    if (!mod_id || !SafeModId(mod_id) || !message_utf8) return false;
    if (level < CRIMSON_LOG_TRACE || level > CRIMSON_LOG_ERROR) return false;

    const std::string category = SanitizeCategory(category_utf8);
    const std::string message = SanitizeMessage(message_utf8);
    const std::string timestamp = FormatUtcTimestamp();

    // 按宿主格式拼接单行日志：[UTC] [LEVEL] ([category] )message\r\n
    // Assemble the single log line in host format: [UTC] [LEVEL] ([category] )message\r\n
    std::string line;
    line.reserve(timestamp.size() + category.size() + message.size() + 24);
    line += '[';
    line += timestamp;
    line += "] [";
    line += LevelTag(level);
    line += "] ";
    if (!category.empty()) {
        line += '[';
        line += category;
        line += "] ";
    }
    line += message;
    line += "\r\n";

    bool mirrorHost = false;
    {
        auto& st = State();
        std::lock_guard<std::mutex> lock(st.mutex);
        if (st.stopping) return false;
        auto it = st.channels.find(mod_id);
        if (it == st.channels.end()) {
            ModLogChannel ch;
            ch.mod_id = mod_id;
            it = st.channels.emplace(mod_id, std::move(ch)).first;
        }
        ModLogChannel& ch = it->second;
        if (level < ch.min_level) return true;
        mirrorHost = (ch.flags & CRIMSON_MOD_LOG_MIRROR_HOST) != 0;
        if (st.queue.size() >= kMaxQueuedModLogLines) {
            ++ch.dropped_lines;
            return false;
        }
        st.EnsureWorkerLocked();
        st.queue.push_back(QueuedModLogEntry{
            mod_id,
            std::move(line),
            (ch.flags & CRIMSON_MOD_LOG_FLUSH_IMMEDIATELY) != 0
        });
        ++st.enqueued_seq;
        st.cv.notify_one();
    }

    if (mirrorHost) {
        const char* cat = category.empty() ? "" : category.c_str();
        if (level >= CRIMSON_LOG_ERROR) {
            LogError("[mod:%s%s%s] %s", mod_id, cat[0] ? ":" : "", cat, message.c_str());
        } else if (level >= CRIMSON_LOG_WARN) {
            LogWarn("[mod:%s%s%s] %s", mod_id, cat[0] ? ":" : "", cat, message.c_str());
        } else {
            LogInfo("[mod:%s%s%s] %s", mod_id, cat[0] ? ":" : "", cat, message.c_str());
        }
    }
    return true;
}

bool ModLogStore::Flush(const char* mod_id) {
    if (!mod_id || !SafeModId(mod_id)) return false;
    auto& st = State();
    std::unique_lock<std::mutex> lock(st.mutex);
    auto it = st.channels.find(mod_id);
    if (it == st.channels.end()) return false;
    const std::uint64_t target = st.enqueued_seq;
    if (st.worker_started && !st.stopping) {
        st.flush_cv.wait(lock, [&] { return st.processed_seq >= target || st.stopping; });
    }
    it = st.channels.find(mod_id);
    if (it != st.channels.end() && it->second.file_handle != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(it->second.file_handle);
    }
    return true;
}

std::uint32_t ModLogStore::CopyLogPath(const char* mod_id, char* out_path_utf8, std::uint32_t capacity) {
    if (out_path_utf8 && capacity > 0) out_path_utf8[0] = '\0';
    if (!mod_id || !SafeModId(mod_id)) return 0;

    std::wstring path;
    {
        auto& st = State();
        std::lock_guard<std::mutex> lock(st.mutex);
        if (st.stopping) return 0;
        auto it = st.channels.find(mod_id);
        if (it == st.channels.end()) {
            ModLogChannel ch;
            ch.mod_id = mod_id;
            it = st.channels.emplace(mod_id, std::move(ch)).first;
        }
        if (!st.EnsureChannelOpenedLocked(it->second)) return 0;
        path = it->second.file_path;
    }

    const std::string utf8 = WideToUtf8(path);
    if (utf8.empty() || utf8.size() >= UINT32_MAX) return 0;
    const auto required = static_cast<std::uint32_t>(utf8.size() + 1);
    if (out_path_utf8 && capacity >= required) {
        std::memcpy(out_path_utf8, utf8.c_str(), required);
    }
    return required;
}

void ModLogStore::CloseMod(const std::string& mod_id) {
    if (mod_id.empty()) return;
    auto& st = State();
    std::unique_lock<std::mutex> lock(st.mutex);
    const std::uint64_t target = st.enqueued_seq;
    if (st.worker_started && !st.stopping) {
        st.flush_cv.wait(lock, [&] { return st.processed_seq >= target || st.stopping; });
    }
    auto it = st.channels.find(mod_id);
    if (it != st.channels.end()) {
        st.CloseChannelLocked(it->second);
        st.channels.erase(it);
    }
}

void ModLogStore::Shutdown() {
    auto& st = State();
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(st.mutex);
        st.stopping = true;
        st.cv.notify_all();
        if (st.worker_started && st.worker.joinable()) {
            toJoin = std::move(st.worker);
            st.worker_started = false;
        }
    }
    if (toJoin.joinable()) {
        toJoin.join();
    }
    std::lock_guard<std::mutex> lock(st.mutex);
    for (auto& [_, ch] : st.channels) {
        st.CloseChannelLocked(ch);
    }
    st.channels.clear();
    st.queue.clear();
}

} // namespace cmm
