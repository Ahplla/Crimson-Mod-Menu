#include "cmm_thread_dump.h"

#include "cmm_diagnostics.h"
#include "cmm_log.h"
#include <dbghelp.h>
#include <wct.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <algorithm>
#include <array>
#include <atomic>
#include <filesystem>
#include <map>
#include <vector>

namespace cmm::thread_dump {
namespace {

enum Kind { Unhandled, FirstChance, CallbackTimeout, Count };
constexpr const wchar_t* suffix[Count] = {L"unhandled", L"first-chance", L"callback-timeout"};
struct Request {
    HANDLE ready = nullptr;
    HANDLE done = nullptr;
    LONG claimed = 0;
    DWORD tid = 0;
    EXCEPTION_RECORD record{};
    CONTEXT context{};
    std::wstring path, temp;
};
Request requests[Count];
SRWLOCK lifetime = SRWLOCK_INIT;
HANDLE stopEvent = nullptr, worker = nullptr;
DWORD workerId = 0;
HMODULE dbghelp = nullptr;
decltype(&MiniDumpWriteDump) writeDump = nullptr;

WindowProvider gameWindow = nullptr;
std::wstring hangPrefix;
std::filesystem::path retentionBase;
HANDLE retentionEvent = nullptr;
std::atomic<int> retentionLimit{kMaxReportsPerType};

bool ValidHangStamp(std::wstring_view stamp) {
    if (stamp.size() != 20 || stamp.back() != L'Z') return false;
    for (size_t i = 0; i < 19; ++i) {
        if (i == 8 || i == 15) {
            if (stamp[i] != L'-') return false;
        } else if (stamp[i] < L'0' || stamp[i] > L'9') return false;
    }
    return true;
}

enum { WindowHang = Count, SessionCrashLog, ReportTypeCount };

int ReportType(std::wstring_view stem, std::wstring_view extension) {
    const auto endPid = stem.find_first_not_of(L"0123456789");
    if (stem.empty() || endPid == 0) return -1;
    if (endPid == stem.npos) return extension == L".log" ? SessionCrashLog : -1;
    if (stem[endPid] != L'-') return -1;
    stem.remove_prefix(endPid + 1);
    if (extension == L".dmp") {
        for (int i = 0; i < Count; ++i)
            if (stem == suffix[i]) return i;
    }
    constexpr std::wstring_view hang = L"window-hang-";
    if ((extension == L".log" || extension == L".dmp") && stem.starts_with(hang) &&
        ValidHangStamp(stem.substr(hang.size()))) return WindowHang;
    return -1;
}

struct RetainedReport {
    ULONGLONG modified = 0;
    std::vector<std::wstring> files;
};

ULONGLONG retryPruneAt = 0;

void PruneReports() noexcept {
    retryPruneAt = 0;
    try {
        const auto dir = retentionBase.parent_path();
        const auto prefix = retentionBase.filename().wstring() + L"-crash-";
        WIN32_FIND_DATAW entry{};
        const auto pattern = dir / (prefix + L"*");
        struct Search {
            HANDLE handle;
            ~Search() { if (handle != INVALID_HANDLE_VALUE) FindClose(handle); }
        } search{FindFirstFileW(pattern.c_str(), &entry)};
        if (search.handle == INVALID_HANDLE_VALUE) return;
        std::array<std::map<std::wstring, RetainedReport>, ReportTypeCount> groups;
        do {
            if (entry.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring_view name(entry.cFileName);
            const auto dot = name.rfind(L'.');
            if (!name.starts_with(prefix) || dot == name.npos || dot <= prefix.size()) continue;
            const auto stem = name.substr(prefix.size(), dot - prefix.size());
            const int type = ReportType(stem, name.substr(dot));
            if (type < 0) continue;
            auto& report = groups[type][std::wstring(stem)];
            const auto& ft = entry.ftLastWriteTime;
            const auto modified = (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
            report.modified = (std::max)(report.modified, modified);
            report.files.push_back((dir / entry.cFileName).wstring());
        } while (FindNextFileW(search.handle, &entry));
        if (GetLastError() != ERROR_NO_MORE_FILES) return;
        const auto limit = static_cast<size_t>(retentionLimit.load());
        for (const auto& group : groups) {
            if (group.size() <= limit) continue;
            std::vector<const RetainedReport*> newest;
            for (const auto& [stem, report] : group) newest.push_back(&report);
            std::stable_sort(newest.begin(), newest.end(), [](auto a, auto b) {
                return a->modified > b->modified;
            });
            for (size_t i = limit; i < newest.size(); ++i)
                for (const auto& file : newest[i]->files) {
                    if (!DeleteFileW(file.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND)
                        retryPruneAt = GetTickCount64() + 60000;
                }
        }
    } catch (...) {
        // 内存不足时保留报告，下次清理时重试。
        // Preserve reports under memory pressure and retry on the next cleanup.
        retryPruneAt = GetTickCount64() + 60000;
    }
}

struct WindowEpisode {
    HWND window = nullptr;
    DWORD tid = 0;
    unsigned generation = 0;
    ULONGLONG since = 0, lastProbe = 0;
    bool reported = false;
    std::wstring logPath;
};

ULONGLONG AwakeMilliseconds() {
    ULONGLONG ticks = 0;
    QueryUnbiasedInterruptTime(&ticks);
    return ticks / 10000;
}

const char* WaitObjectType(WCT_OBJECT_TYPE type) {
    switch (type) {
    case WctCriticalSectionType: return "critical-section";
    case WctSendMessageType: return "send-message";
    case WctMutexType: return "mutex";
    case WctAlpcType: return "ALPC";
    case WctComType: return "COM";
    case WctComActivationType: return "COM-activation";
    case WctThreadWaitType: return "thread-wait";
    case WctProcessWaitType: return "process-wait";
    case WctThreadType: return "thread";
    case WctSocketIoType: return "socket-IO";
    case WctSmbIoType: return "SMB-IO";
    default: return "unknown";
    }
}

void WriteWaitChain(FILE* log, DWORD tid) {
    auto session = OpenThreadWaitChainSession(0, nullptr);
    WAITCHAIN_NODE_INFO nodes[WCT_MAX_NODE_COUNT]{};
    DWORD count = WCT_MAX_NODE_COUNT;
    BOOL cycle = FALSE;
    if (session && GetThreadWaitChain(session, 0, WCTP_GETINFO_ALL_FLAGS, tid, &count, nodes, &cycle)) {
        std::fprintf(log, "wait_chain_nodes=%lu cycle=%d\n", count, static_cast<int>(cycle));
        for (DWORD i = 0; i < count; ++i) {
            const auto& node = nodes[i];
            std::fprintf(log, "node[%lu] type=%s(%d) status=%d", i, WaitObjectType(node.ObjectType), node.ObjectType, node.ObjectStatus);
            if (node.ObjectType == WctThreadType)
                std::fprintf(log, " thread pid=%lu tid=%lu wait_ms=%lu switches=%lu", node.ThreadObject.ProcessId,
                    node.ThreadObject.ThreadId, node.ThreadObject.WaitTime, node.ThreadObject.ContextSwitches);
            else {
                char name[WCT_OBJNAME_LENGTH * 4 + 1]{};
                WideCharToMultiByte(CP_UTF8, 0, node.LockObject.ObjectName, -1, name, sizeof(name), nullptr, nullptr);
                std::fprintf(log, " object=%s", name);
            }
            std::fputc('\n', log);
        }
    } else {
        std::fprintf(log, "wait_chain_unavailable win32_error=%lu\n", GetLastError());
    }
    if (session) CloseThreadWaitChainSession(session);
}

DWORD SaveDump(const std::wstring& path, const std::wstring& temp, const char* note,
               MINIDUMP_EXCEPTION_INFORMATION* fault, DWORD moveFlags) {
    if (!writeDump) return ERROR_PROC_NOT_FOUND;
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return GetLastError();
    MINIDUMP_USER_STREAM stream{CommentStreamA, static_cast<ULONG>(std::strlen(note) + 1), const_cast<char*>(note)};
    MINIDUMP_USER_STREAM_INFORMATION streams{1, &stream};
    const BOOL saved = writeDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal, fault, &streams, nullptr);
    DWORD error = saved ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    if (saved && !MoveFileExW(temp.c_str(), path.c_str(), moveFlags)) error = GetLastError();
    if (error) DeleteFileW(temp.c_str());
    return error;
}

void CaptureWindowHang(WindowEpisode& episode, ULONGLONG elapsed) {
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    wchar_t timestamp[48];
    swprintf_s(timestamp, L"%04u%02u%02u-%02u%02u%02u-%03uZ", utc.wYear, utc.wMonth, utc.wDay,
               utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds);
    const auto base = hangPrefix + timestamp;
    episode.logPath = base + L".log";
    FILE* log = nullptr;
    _wfopen_s(&log, episode.logPath.c_str(), L"wb");
    if (log) {
        std::fprintf(log, "window_unresponsive utc=%ls pid=%lu tid=%lu hwnd=%p elapsed_ms=%llu\n", timestamp,
                     GetCurrentProcessId(), episode.tid, static_cast<void*>(episode.window), elapsed);
        std::fflush(log);
        WriteWaitChain(log, episode.tid);
        std::fflush(log);
    }
    const auto path = base + L".dmp";
    char note[96];
    sprintf_s(note, "trigger=window-hang thread_id=%lu elapsed_ms=%llu", episode.tid, elapsed);
    const auto error = SaveDump(path, path + L".tmp", note, nullptr, 0);
    if (log) {
        std::fprintf(log, "minidump_win32_error=%lu\n", error);
        std::fclose(log);
    }
}

void ProbeWindow(WindowEpisode& episode) {
    auto& diagnostics = Diagnostics::Instance();
    const unsigned generation = diagnostics.SettingsGeneration();
    const HWND hwnd = diagnostics.Enabled() && IsHostLoggingEnabled() && gameWindow ? gameWindow() : nullptr;
    DWORD pid = 0;
    const DWORD tid = hwnd ? GetWindowThreadProcessId(hwnd, &pid) : 0;
    if (hwnd != episode.window || tid != episode.tid || generation != episode.generation)
        episode = {hwnd, tid, generation};
    if (!tid || pid != GetCurrentProcessId() || tid == GetCurrentThreadId()) return;

    const auto start = AwakeMilliseconds();
    SetLastError(ERROR_SUCCESS);
    const bool responded = SendMessageTimeoutW(hwnd, WM_NULL, 0, 0, SMTO_BLOCK | SMTO_ERRORONEXIT,
                                               100, nullptr) != 0;
    const DWORD error = GetLastError();
    const auto end = AwakeMilliseconds();
    if (!diagnostics.Enabled() || !IsHostLoggingEnabled() || generation != diagnostics.SettingsGeneration() || hwnd != gameWindow() ||
        GetWindowThreadProcessId(hwnd, &pid) != tid || pid != GetCurrentProcessId()) {
        episode = {};
        return;
    }
    if (responded) {
        if (episode.reported) {
            FILE* log = nullptr;
            if (!_wfopen_s(&log, episode.logPath.c_str(), L"r+b")) {
                if (!_fseeki64(log, 0, SEEK_END))
                    std::fprintf(log, "window_responding observed_duration_ms=%llu\n", end - episode.since);
                std::fclose(log);
            }
        }
        episode = {hwnd, tid, generation};
        return;
    }
    if (error != ERROR_SUCCESS && error != ERROR_TIMEOUT) {
        episode = {};
        return;
    }
    // 检测线程本身被暂停或延迟时，不能把缺失的采样计为窗口未响应。
    // A suspended or delayed monitor provides no evidence of a continuously unresponsive window.
    if (!episode.reported && (!episode.since || start - episode.lastProbe > 1000 || end - start > 1000))
        episode.since = end - start > 1000 ? end : start;
    episode.lastProbe = end;
    if (!episode.reported && end - episode.since >= 5000) {
        episode.reported = true;
        CaptureWindowHang(episode, end - episode.since);
        PruneReports();
    }
}

DWORD WINAPI WriteRequests(void*) {
    WindowEpisode episode;
    HANDLE events[] = {stopEvent, requests[Unhandled].ready, requests[FirstChance].ready, requests[CallbackTimeout].ready, retentionEvent};
    for (;;) {
        const DWORD timeout = gameWindow ? 250 : (retryPruneAt ? 60000 : INFINITE);
        const DWORD wait = WaitForMultipleObjects(2 + Count, events, FALSE, timeout);
        if (wait == WAIT_OBJECT_0 + 1 + Count) {
            PruneReports();
            continue;
        }
        if (wait == WAIT_TIMEOUT) {
            if (retryPruneAt && GetTickCount64() >= retryPruneAt) PruneReports();
            try {
                ProbeWindow(episode);
            } catch (...) {
                episode = {};
            }
            continue;
        }
        if (wait < WAIT_OBJECT_0 + 1 || wait > WAIT_OBJECT_0 + Count) return 0;
        const auto kind = static_cast<Kind>(wait - WAIT_OBJECT_0 - 1);
        auto& req = requests[kind];
        EXCEPTION_POINTERS ep{&req.record, &req.context};
        MINIDUMP_EXCEPTION_INFORMATION info{req.tid, &ep, FALSE};
        char note[96];
        sprintf_s(note, "trigger=%ls thread_id=%lu", suffix[kind], req.tid);
        SaveDump(req.path, req.temp, note, kind == CallbackTimeout ? nullptr : &info, MOVEFILE_REPLACE_EXISTING);
        SetEvent(req.done);
        PruneReports();
    }
}

void ReleaseResources() {
    if (worker) CloseHandle(worker);
    worker = nullptr;
    workerId = 0;
    gameWindow = nullptr;
    hangPrefix.clear();
    retentionBase.clear();
    if (retentionEvent) CloseHandle(retentionEvent);
    retentionEvent = nullptr;
    if (stopEvent) CloseHandle(stopEvent);
    stopEvent = nullptr;
    for (auto& req : requests) {
        if (req.ready) CloseHandle(req.ready);
        if (req.done) CloseHandle(req.done);
        req = {};
    }
    if (dbghelp) FreeLibrary(dbghelp);
    dbghelp = nullptr;
    writeDump = nullptr;
}

void Submit(Kind kind, DWORD tid, EXCEPTION_POINTERS* ep) {
    // 异常可能发生在初始化、卸载或转储线程内部。避免在这些路径上等待自身。
    // Exceptions can occur during setup, teardown or inside the writer. Avoid waiting on ourselves in those paths.
    if (!TryAcquireSRWLockShared(&lifetime)) return;
    auto& req = requests[kind];
    if (worker && writeDump && GetCurrentThreadId() != workerId && !InterlockedCompareExchange(&req.claimed, 1, 0)) {
        req.tid = tid;
        if (ep) {
            req.record = *ep->ExceptionRecord;
            req.record.ExceptionRecord = nullptr;
            req.context = *ep->ContextRecord;
        }
        SetEvent(req.ready);
        // 在有限时间内保留异常线程的栈，回调超时报告由后台线程异步完成。
        // Keep the faulting stack live for a bounded interval. A watchdog request is entirely asynchronous.
        if (ep) WaitForSingleObject(req.done, kind == Unhandled ? 5000 : 1000);
    }
    ReleaseSRWLockShared(&lifetime);
}
}

void SetRetentionLimit(int limit) {
    AcquireSRWLockShared(&lifetime);
    retentionLimit.store(std::clamp(limit, 1, kMaxReportsPerType));
    if (retentionEvent) SetEvent(retentionEvent);
    ReleaseSRWLockShared(&lifetime);
}

bool Start(const wchar_t* logBase, WindowProvider window) {
    AcquireSRWLockExclusive(&lifetime);
    if (!worker) {
        dbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (dbghelp) writeDump = reinterpret_cast<decltype(writeDump)>(GetProcAddress(dbghelp, "MiniDumpWriteDump"));
        stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        retentionEvent = CreateEventW(nullptr, FALSE, TRUE, nullptr);
        bool ready = stopEvent && retentionEvent && (writeDump || window);
        try {
            retentionBase = logBase && *logBase ? logBase : L"CrimsonModMenu";
            const auto prefix = retentionBase.wstring() +
                                L"-crash-" + std::to_wstring(GetCurrentProcessId()) + L"-";
            hangPrefix = prefix + L"window-hang-";
            gameWindow = window;
            for (int i = 0; i < Count && ready; ++i) {
                auto& req = requests[i];
                req.path = prefix + suffix[i] + L".dmp";
                req.temp = req.path + L".tmp";
                req.ready = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                req.done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
                ready = req.ready && req.done;
            }
        } catch (...) {
            ready = false;
        }
        if (ready) worker = CreateThread(nullptr, 0, WriteRequests, nullptr, 0, &workerId);
        if (!worker) ReleaseResources();
    }
    const bool running = worker != nullptr;
    ReleaseSRWLockExclusive(&lifetime);
    return running;
}

bool Stop() {
    AcquireSRWLockExclusive(&lifetime);
    if (worker) SetEvent(stopEvent);
    const bool stopped = !worker || WaitForSingleObject(worker, 5000) == WAIT_OBJECT_0;
    if (stopped) ReleaseResources();
    ReleaseSRWLockExclusive(&lifetime);
    return stopped;
}

void OnException(EXCEPTION_POINTERS* ep, bool unhandled) {
    if (ep && ep->ContextRecord && ep->ExceptionRecord)
        Submit(unhandled ? Unhandled : FirstChance, GetCurrentThreadId(), ep);
}

void OnCallbackTimeout(DWORD threadId) {
    Submit(CallbackTimeout, threadId, nullptr);
}
}
