#include "cmm_thread_dump.h"

#include "cmm_diagnostics.h"
#include "cmm_log.h"
#include <dbghelp.h>
#include <tlhelp32.h>
#include <wct.h>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <share.h>
#include <string>
#include <string_view>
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
    // 不含唯一后缀的基础路径；每种类型首个转储使用固定文件名，重复请求改用带时间戳与序号的唯一名。
    // Base path without the unique suffix; the first dump of each kind uses the fixed file name and repeat requests switch to a unique name with a timestamp and sequence.
    std::wstring base;
    bool used = false;
    std::wstring path, temp;
};
Request requests[Count];
// 转储文件名唯一序号，保证同毫秒内的同类请求也不会互相覆盖。
// Unique sequence for dump file names so same-kind requests within one millisecond cannot overwrite each other.
std::atomic<unsigned long> g_dumpSequence{0};
SRWLOCK lifetime = SRWLOCK_INIT;
HANDLE stopEvent = nullptr, worker = nullptr;
DWORD workerId = 0;
std::wstring dumperApplication;
std::wstring dumperCommandPrefix;
std::wstring dumperWorkingDirectory;
bool dumperMissingLogged = false;

// 共享负载版本号与跨进程单次 MiniDumpWriteDump 请求结构
// Shared payload version and fixed-layout cross-process MiniDumpWriteDump request structure
inline constexpr std::uint32_t kDumpJobVersion = 1;
struct DumpJobPayload {
    std::uint32_t version = kDumpJobVersion;
    std::uint32_t size = sizeof(DumpJobPayload);
    DWORD pid = 0;
    DWORD tid = 0;
    DWORD moveFlags = 0;
    std::uint32_t hasException = 0;
    EXCEPTION_RECORD exceptionRecord{};
    CONTEXT contextRecord{};
    wchar_t dumpPath[1024]{};
    wchar_t tempPath[1024]{};
    char note[128]{};
};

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

// 校验转储文件名中的“时间戳-序号”唯一后缀（序号可选），供保留清理识别新式唯一文件名。
// Validate the "timestamp-sequence" unique suffix in dump file names (sequence optional) so retention pruning recognizes the new unique file names.
bool ValidDumpStamp(std::wstring_view text) {
    if (text.size() < 20 || !ValidHangStamp(text.substr(0, 20))) return false;
    if (text.size() == 20) return true;
    if (text[20] != L'-' || text.size() == 21) return false;
    for (size_t i = 21; i < text.size(); ++i) {
        if (text[i] < L'0' || text[i] > L'9') return false;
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
        for (int i = 0; i < Count; ++i) {
            const std::wstring_view kind(suffix[i]);
            if (stem == kind) return i;
            // 新式唯一文件名形如 <类型>-<时间戳>-<序号>，同样归入该类型保留组。
            // New unique file names take the form <kind>-<timestamp>-<sequence> and join the same retention group.
            if (stem.size() > kind.size() + 1 && stem.substr(0, kind.size()) == kind &&
                stem[kind.size()] == L'-' && ValidDumpStamp(stem.substr(kind.size() + 1))) {
                return i;
            }
        }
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

// 模块区间与短名，用于把线程栈上的地址映射到所属模块。
// Module range plus short name, used to map a stack address to its owning module.
struct ModuleRange {
    std::uintptr_t begin = 0;
    std::uintptr_t end = 0;
    std::wstring name;
};

// 线程 CPU 记账值，单位是 100 纳秒，由 FILETIME 直接换算而来。
// Thread CPU accounting in 100-nanosecond units, taken straight from FILETIME.
struct CpuSample {
    ULONGLONG user = 0;
    ULONGLONG kernel = 0;
};

struct WindowEpisode {
    HWND window = nullptr;
    DWORD tid = 0;
    unsigned generation = 0;
    ULONGLONG since = 0, lastProbe = 0;
    bool reported = false;
    std::wstring logPath;
    // 卡顿起点的线程与进程 CPU 基线，恢复时用差值回答“这段时间是谁在吃 CPU”。
    // Thread and process CPU baselines taken when the stall starts, so the recovery can answer who consumed the CPU.
    std::map<DWORD, CpuSample> cpuBase;
    ULONGLONG processUserBase = 0, processKernelBase = 0;
};

using QueryThreadInformation = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);

// 把 FILETIME 转成 100 纳秒计数。
// Convert a FILETIME into a 100-nanosecond count.
ULONGLONG FileTimeTicks(const FILETIME& value) {
    ULARGE_INTEGER combined{};
    combined.LowPart = value.dwLowDateTime;
    combined.HighPart = value.dwHighDateTime;
    return combined.QuadPart;
}

std::string Narrow(std::wstring_view text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string narrow(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), narrow.data(), length, nullptr, nullptr);
    return narrow;
}

// 模块快照必须在挂起任何线程之前完成，快照 API 会进入加载器锁。
// The module snapshot must happen before any thread is suspended, because the snapshot API enters the loader lock.
std::vector<ModuleRange> SnapshotModules() {
    std::vector<ModuleRange> modules;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snapshot == INVALID_HANDLE_VALUE) return modules;
    MODULEENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Module32FirstW(snapshot, &entry)) {
        do {
            const auto begin = reinterpret_cast<std::uintptr_t>(entry.modBaseAddr);
            modules.push_back({begin, begin + entry.modBaseSize, std::wstring(entry.szModule)});
        } while (Module32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    std::sort(modules.begin(), modules.end(), [](const ModuleRange& left, const ModuleRange& right) { return left.begin < right.begin; });
    return modules;
}

const ModuleRange* FindModule(const std::vector<ModuleRange>& modules, std::uintptr_t address) {
    const auto next = std::upper_bound(modules.begin(), modules.end(), address,
        [](std::uintptr_t value, const ModuleRange& module) { return value < module.begin; });
    if (next == modules.begin()) return nullptr;
    const auto& candidate = *(next - 1);
    return address < candidate.end ? &candidate : nullptr;
}

std::string ModuleLabel(const std::vector<ModuleRange>& modules, std::uintptr_t address) {
    if (!address) return {};
    const auto* module = FindModule(modules, address);
    if (!module) return {};
    char offset[32]{};
    std::snprintf(offset, sizeof(offset), "+0x%llX", static_cast<unsigned long long>(address - module->begin));
    return Narrow(module->name) + offset;
}

QueryThreadInformation ThreadInformationQuery() {
    static const auto query = reinterpret_cast<QueryThreadInformation>(
        GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
    return query;
}

// 线程栈基址取自该线程自己的 TEB，启动链的帧始终留在栈顶下方。
// The stack base comes from the thread own TEB, and the start chain frames always stay just below the stack top.
std::uintptr_t ThreadStackBase(QueryThreadInformation query, HANDLE thread) {
    if (!query) return 0;
    struct BasicInformation {
        LONG status;
        void* teb;
        void* clientId[2];
        std::uintptr_t affinity;
        LONG priority;
        ULONG basePriority;
    } info{};
    if (query(thread, 0, &info, sizeof(info), nullptr) < 0 || !info.teb) return 0;
    struct TibHeader {
        void* exceptionList;
        void* stackBase;
    } header{};
    SIZE_T read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), info.teb, &header, sizeof(header), &read) || read != sizeof(header)) return 0;
    return reinterpret_cast<std::uintptr_t>(header.stackBase);
}

void* ThreadStartAddress(QueryThreadInformation query, HANDLE thread) {
    if (!query) return nullptr;
    void* start = nullptr;
    if (query(thread, 9, &start, sizeof(start), nullptr) < 0) return nullptr;
    return start;
}

// 返回地址前一条指令必须是 call，否则该槽位只是栈上的普通数据。
// A return address must be preceded by a call instruction, otherwise the slot is plain stack data.
bool IsReturnAddress(std::uintptr_t address) {
    if (address < 8) return false;
    unsigned char bytes[8]{};
    SIZE_T read = 0;
    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address - 8), bytes, sizeof(bytes), &read) ||
        read != sizeof(bytes))
        return false;
    if (bytes[3] == 0xE8) return true;
    return bytes[2] == 0xFF && (bytes[3] == 0x15 || bytes[3] == 0x55);
}

// 挂起守卫：确保目标线程在任何退出路径上都被恢复，避免恢复失败后线程永久保持挂起。
// Suspend guard: guarantees the target thread is resumed on every exit path so a failed resume cannot leave the thread suspended forever.
struct ThreadResumeGuard {
    HANDLE thread = nullptr;
    bool suspended = false;
    ~ThreadResumeGuard() {
        if (suspended && thread) ResumeThread(thread);
    }
};

// 从栈顶往下扫描：启动链固定经过 RtlUserThreadStart、BaseThreadInitThunk 与 CRT，第一个不属于启动链的模块即线程归属。
// Scan downward from the stack top: the start chain always runs through RtlUserThreadStart, BaseThreadInitThunk and the CRT, and the first module outside that chain owns the thread.
void WriteThreadLine(FILE* log, DWORD tid, const std::vector<ModuleRange>& modules, QueryThreadInformation query) {
    const HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, tid);
    if (!thread) {
        std::fprintf(log, "thread tid=%lu owner=unknown top=unknown start=unknown win32_error=%lu\n", tid, GetLastError());
        return;
    }
    std::uintptr_t owner = 0, top = 0, instruction = 0;
    const void* start = ThreadStartAddress(query, thread);
    // 栈窗口缓冲在挂起线程之前就分配在本帧栈上：被挂起的线程可能正持有进程堆锁，挂起期间任何堆分配都会死锁。
    // The stack window lives on this frame and exists before the suspend: a suspended thread may hold the process heap lock, so any heap allocation inside the suspend window deadlocks.
    constexpr std::size_t kWindow = 2048;
    std::array<unsigned char, kWindow> bytes{};
    ThreadResumeGuard resumeGuard;
    if (SuspendThread(thread) != static_cast<DWORD>(-1)) {
        resumeGuard.thread = thread;
        resumeGuard.suspended = true;
        CONTEXT context{};
        context.ContextFlags = CONTEXT_CONTROL;
        const std::uintptr_t stackBase = ThreadStackBase(query, thread);
        const bool captured = GetThreadContext(thread, &context) != FALSE;
        if (captured) instruction = static_cast<std::uintptr_t>(context.Rip);
        if (captured && stackBase > static_cast<std::uintptr_t>(context.Rsp)) {
            const std::size_t window = (std::min)(kWindow, static_cast<std::size_t>(stackBase - static_cast<std::uintptr_t>(context.Rsp)));
            SIZE_T read = 0;
            if (ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(stackBase - window), bytes.data(), window, &read) &&
                read >= sizeof(std::uint64_t)) {
                std::size_t offset = (static_cast<std::size_t>(read) / sizeof(std::uint64_t)) * sizeof(std::uint64_t);
                while (offset >= sizeof(std::uint64_t)) {
                    offset -= sizeof(std::uint64_t);
                    std::uint64_t value = 0;
                    std::memcpy(&value, bytes.data() + offset, sizeof(value));
                    const auto address = static_cast<std::uintptr_t>(value);
                    const auto* module = FindModule(modules, address);
                    if (!module || !IsReturnAddress(address)) continue;
                    if (!top) top = address;
                    if (!IsThreadStartModule(module->name)) {
                        owner = address;
                        break;
                    }
                }
            }
        }
        // 检查恢复返回值：恢复失败时守卫析构会再尝试一次，并把失败记录到诊断日志。
        // Check the resume return value: on failure the guard destructor retries once and the failure is logged.
        if (ResumeThread(thread) == static_cast<DWORD>(-1)) {
            std::fprintf(log, "thread tid=%lu resume_failed win32_error=%lu\n", tid, GetLastError());
        } else {
            resumeGuard.suspended = false;
        }
    }
    const auto instructionLabel = ModuleLabel(modules, instruction);
    const auto ownerLabel = ModuleLabel(modules, owner);
    const auto topLabel = ModuleLabel(modules, top);
    const auto startLabel = ModuleLabel(modules, reinterpret_cast<std::uintptr_t>(start));
    std::fprintf(log, "thread tid=%lu owner=%s top=%s start=%s rip=%s\n", tid,
                 ownerLabel.empty() ? "unknown" : ownerLabel.c_str(),
                 topLabel.empty() ? "unknown" : topLabel.c_str(),
                 startLabel.empty() ? "unknown" : startLabel.c_str(),
                 instructionLabel.empty() ? "unknown" : instructionLabel.c_str());
    CloseHandle(thread);
}

void WriteThreadOwners(FILE* log) {
    const auto modules = SnapshotModules();
    const auto query = ThreadInformationQuery();
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    std::vector<DWORD> threads;
    if (snapshot != INVALID_HANDLE_VALUE) {
        THREADENTRY32 entry{};
        entry.dwSize = sizeof(entry);
        const DWORD pid = GetCurrentProcessId();
        const DWORD self = GetCurrentThreadId();
        if (Thread32First(snapshot, &entry)) {
            do {
                if (entry.th32OwnerProcessID != pid || entry.th32ThreadID == self) continue;
                threads.push_back(entry.th32ThreadID);
            } while (Thread32Next(snapshot, &entry));
        }
        CloseHandle(snapshot);
    }
    std::fprintf(log, "threads_begin count=%zu\n", threads.size());
    if (!modules.empty())
        for (const DWORD tid : threads) WriteThreadLine(log, tid, modules, query);
    std::fprintf(log, "threads_end\n");
}

std::map<DWORD, CpuSample> SnapshotThreadCpu() {
    std::map<DWORD, CpuSample> samples;
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return samples;
    THREADENTRY32 entry{};
    entry.dwSize = sizeof(entry);
    const DWORD pid = GetCurrentProcessId();
    if (Thread32First(snapshot, &entry)) {
        do {
            if (entry.th32OwnerProcessID != pid) continue;
            const HANDLE thread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, entry.th32ThreadID);
            if (!thread) continue;
            FILETIME created{}, exited{}, user{}, kernel{};
            if (GetThreadTimes(thread, &created, &exited, &user, &kernel))
                samples[entry.th32ThreadID] = {FileTimeTicks(user), FileTimeTicks(kernel)};
            CloseHandle(thread);
        } while (Thread32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return samples;
}

// 记录卡顿起点的 CPU 基线，恢复时用差值得出这段时间的真实消耗。
// Record CPU baselines when the stall starts so the recovery can report real consumption for the interval.
void CaptureCpuBaseline(WindowEpisode& episode) {
    episode.cpuBase = SnapshotThreadCpu();
    FILETIME created{}, exited{}, user{}, kernel{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &user, &kernel)) {
        episode.processUserBase = FileTimeTicks(user);
        episode.processKernelBase = FileTimeTicks(kernel);
    }
}

// 卡顿结束后追加 CPU 账目：进程级总量说明是不是本进程在吃 CPU，线程级前列说明具体是哪条线程。
// Append the CPU ledger after the stall: the process total shows whether this process consumed the CPU, and the top threads show which ones.
void WriteCpuDelta(FILE* log, const WindowEpisode& episode, ULONGLONG elapsedMs) {
    const auto now = SnapshotThreadCpu();
    struct ThreadDelta {
        DWORD tid;
        ULONGLONG user;
        ULONGLONG kernel;
    };
    std::vector<ThreadDelta> deltas;
    ULONGLONG threadUser = 0, threadKernel = 0;
    for (const auto& [tid, sample] : now) {
        const auto base = episode.cpuBase.find(tid);
        if (base == episode.cpuBase.end()) continue;
        const ULONGLONG userDelta = sample.user > base->second.user ? sample.user - base->second.user : 0;
        const ULONGLONG kernelDelta = sample.kernel > base->second.kernel ? sample.kernel - base->second.kernel : 0;
        if (!userDelta && !kernelDelta) continue;
        threadUser += userDelta;
        threadKernel += kernelDelta;
        deltas.push_back({tid, userDelta, kernelDelta});
    }
    std::sort(deltas.begin(), deltas.end(), [](const ThreadDelta& left, const ThreadDelta& right) {
        return left.user + left.kernel > right.user + right.kernel;
    });
    ULONGLONG processUser = 0, processKernel = 0;
    FILETIME created{}, exited{}, user{}, kernel{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &user, &kernel)) {
        const ULONGLONG totalUser = FileTimeTicks(user), totalKernel = FileTimeTicks(kernel);
        processUser = totalUser > episode.processUserBase ? totalUser - episode.processUserBase : 0;
        processKernel = totalKernel > episode.processKernelBase ? totalKernel - episode.processKernelBase : 0;
    }
    std::fprintf(log, "cpu_during_stall elapsed_ms=%llu process_user_ms=%llu process_kernel_ms=%llu thread_user_ms=%llu thread_kernel_ms=%llu threads=%zu\n",
                 elapsedMs, processUser / 10000, processKernel / 10000, threadUser / 10000, threadKernel / 10000, deltas.size());
    constexpr std::size_t kListedThreads = 8;
    for (std::size_t index = 0; index < deltas.size() && index < kListedThreads; ++index) {
        std::fprintf(log, "cpu_thread tid=%lu user_ms=%llu kernel_ms=%llu\n", deltas[index].tid,
                     deltas[index].user / 10000, deltas[index].kernel / 10000);
    }
}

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

// 解析独立进程转储启动器：ASI/DLL 使用系统 rundll32.exe 加载自身导出入口，EXE 直接以子进程参数自启动
// Resolve the out-of-process dump launcher: ASI/DLL uses system rundll32.exe with its exported entry, while EXE relaunches itself
bool ResolveOutOfProcessLauncher(std::wstring& applicationOut, std::wstring& commandPrefixOut,
                                 std::wstring& workingDirectoryOut) {
    applicationOut.clear();
    commandPrefixOut.clear();
    workingDirectoryOut.clear();
    HMODULE selfModule = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&ResolveOutOfProcessLauncher), &selfModule) ||
        !selfModule) {
        return false;
    }
    wchar_t selfPath[2048]{};
    const DWORD selfLen = GetModuleFileNameW(selfModule, selfPath, static_cast<DWORD>(std::size(selfPath)));
    if (selfLen == 0 || selfLen >= std::size(selfPath)) return false;

    if (selfModule == GetModuleHandleW(nullptr)) {
        applicationOut = selfPath;
        commandPrefixOut = L"\"" + applicationOut + L"\" --cmm-crash-dump ";
        return true;
    }

    wchar_t sysDir[MAX_PATH]{};
    const UINT sysLen = GetSystemDirectoryW(sysDir, static_cast<UINT>(std::size(sysDir)));
    if (sysLen == 0 || sysLen >= std::size(sysDir)) return false;
    std::filesystem::path rundll = std::filesystem::path(sysDir) / L"rundll32.exe";
    const DWORD attrs = GetFileAttributesW(rundll.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY)) return false;

    const std::filesystem::path selfFile(selfPath);
    const std::wstring moduleName = selfFile.filename().wstring();
    const std::wstring parentDir = selfFile.parent_path().wstring();
    // 通过子进程工作目录定位模块所在文件夹，命令行仅传文件名以支持父路径包含空格且不依赖 8.3 短路径
    // Anchor the child process working directory to the module folder and pass only the filename so spaces in parent paths work without 8.3 short names
    applicationOut = rundll.wstring();
    if (!parentDir.empty() && !moduleName.empty() && moduleName.find(L' ') == std::wstring::npos) {
        workingDirectoryOut = parentDir;
        commandPrefixOut = L"\"" + applicationOut + L"\" " + moduleName + L",CrimsonModMenu_RunCrashDumpW ";
    } else {
        commandPrefixOut = L"\"" + applicationOut + L"\" \"" + selfPath + L"\",CrimsonModMenu_RunCrashDumpW ";
    }
    return true;
}

// 从命令行末尾解析继承的共享内存映射句柄（兼容 rundll32 仅传参数与 EXE 完整命令行两种格式）
// Parse the inherited shared-memory mapping handle from the end of the command line (supports both rundll32 tail args and full EXE command lines)
HANDLE ParseMappingHandle(const wchar_t* commandLine) {
    if (!commandLine) return nullptr;
    std::size_t end = std::wcslen(commandLine);
    while (end > 0 && std::iswspace(commandLine[end - 1])) --end;
    if (end == 0) return nullptr;
    std::size_t start = end;
    while (start > 0 && !std::iswspace(commandLine[start - 1])) --start;
    wchar_t* parsedEnd = nullptr;
    const unsigned long long raw = std::wcstoull(commandLine + start, &parsedEnd, 10);
    if (parsedEnd != commandLine + end || raw == 0) return nullptr;
    return reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(raw));
}

// 在独立子进程内打开目标进程并写出迷你转储，返回 Win32 错误码（0 表示成功）
// Open the target process from the child process, write the minidump, and return a Win32 error code (0 on success)
DWORD ExecuteDumpJob(DumpJobPayload& job) {
    const HMODULE localDbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!localDbghelp) return GetLastError();
    const auto localWriteDump = reinterpret_cast<decltype(&MiniDumpWriteDump)>(
        GetProcAddress(localDbghelp, "MiniDumpWriteDump"));
    if (!localWriteDump) {
        const DWORD err = GetLastError();
        FreeLibrary(localDbghelp);
        return err ? err : ERROR_PROC_NOT_FOUND;
    }

    HANDLE targetProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ | PROCESS_DUP_HANDLE, FALSE, job.pid);
    if (!targetProcess) {
        targetProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, job.pid);
    }
    if (!targetProcess) {
        const DWORD err = GetLastError();
        FreeLibrary(localDbghelp);
        return err ? err : ERROR_ACCESS_DENIED;
    }

    const HANDLE file = CreateFileW(job.tempPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        CloseHandle(targetProcess);
        FreeLibrary(localDbghelp);
        return err ? err : ERROR_OPEN_FAILED;
    }

    job.note[sizeof(job.note) - 1] = '\0';
    MINIDUMP_USER_STREAM stream{
        CommentStreamA,
        static_cast<ULONG>(std::strlen(job.note) + 1),
        job.note
    };
    MINIDUMP_USER_STREAM_INFORMATION streams{1, &stream};

    EXCEPTION_POINTERS ep{&job.exceptionRecord, &job.contextRecord};
    MINIDUMP_EXCEPTION_INFORMATION mei{job.tid, &ep, FALSE};
    MINIDUMP_EXCEPTION_INFORMATION* fault = job.hasException ? &mei : nullptr;

    const BOOL saved = localWriteDump(targetProcess, job.pid, file, MiniDumpNormal, fault, &streams, nullptr);
    DWORD error = saved ? ERROR_SUCCESS : GetLastError();
    if (!saved && error == ERROR_SUCCESS) error = ERROR_WRITE_FAULT;

    CloseHandle(file);
    CloseHandle(targetProcess);
    FreeLibrary(localDbghelp);

    if (saved && !MoveFileExW(job.tempPath, job.dumpPath, job.moveFlags)) {
        error = GetLastError();
        if (error == ERROR_SUCCESS) error = ERROR_ACCESS_DENIED;
    }
    if (error != ERROR_SUCCESS) DeleteFileW(job.tempPath);
    return error;
}

// 仅在独立转储进程缺失且发生致命未处理异常时作为最后兜底，在进程内临时加载 dbghelp.dll
// Last-resort in-process fallback used only when the standalone dumper is missing during a fatal unhandled crash
DWORD SaveDumpFallbackInProcess(const std::wstring& path, const std::wstring& temp, const char* note,
                                  DWORD tid, const EXCEPTION_POINTERS* fault, DWORD moveFlags) {
    const HMODULE localDbghelp = LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!localDbghelp) return GetLastError();
    const auto localWriteDump = reinterpret_cast<decltype(&MiniDumpWriteDump)>(
        GetProcAddress(localDbghelp, "MiniDumpWriteDump"));
    if (!localWriteDump) {
        const DWORD err = GetLastError();
        FreeLibrary(localDbghelp);
        return err ? err : ERROR_PROC_NOT_FOUND;
    }
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        FreeLibrary(localDbghelp);
        return err;
    }
    MINIDUMP_USER_STREAM stream{CommentStreamA, static_cast<ULONG>(std::strlen(note) + 1), const_cast<char*>(note)};
    MINIDUMP_USER_STREAM_INFORMATION streams{1, &stream};
    EXCEPTION_POINTERS localEp{};
    MINIDUMP_EXCEPTION_INFORMATION mei{};
    MINIDUMP_EXCEPTION_INFORMATION* exceptionInfo = nullptr;
    if (fault && fault->ExceptionRecord && fault->ContextRecord) {
        localEp = *fault;
        mei = {tid, &localEp, FALSE};
        exceptionInfo = &mei;
    }
    const BOOL saved = localWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, MiniDumpNormal,
                                      exceptionInfo, &streams, nullptr);
    DWORD error = saved ? ERROR_SUCCESS : GetLastError();
    CloseHandle(file);
    FreeLibrary(localDbghelp);
    if (saved && !MoveFileExW(temp.c_str(), path.c_str(), moveFlags)) error = GetLastError();
    if (error) DeleteFileW(temp.c_str());
    return error;
}

// 通过匿名共享内存和显式句柄继承列表启动独立转储进程，隔离 dbghelp 锁与磁盘 I/O
// Launch the standalone dumper via anonymous shared memory and an explicit handle list, isolating dbghelp locks and disk I/O
DWORD SaveDumpOutOfProcess(const std::wstring& path, const std::wstring& temp, const char* note,
                             DWORD tid, const EXCEPTION_POINTERS* fault, DWORD moveFlags,
                             DWORD timeoutMs, bool* launchedOut) {
    if (launchedOut) *launchedOut = false;
    if (path.size() >= std::size(DumpJobPayload{}.dumpPath) ||
        temp.size() >= std::size(DumpJobPayload{}.tempPath)) {
        return ERROR_FILENAME_EXCED_RANGE;
    }

    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, &sa, PAGE_READWRITE, 0, sizeof(DumpJobPayload), nullptr);
    if (!mapping) return GetLastError();

    auto* payload = static_cast<DumpJobPayload*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(DumpJobPayload)));
    if (!payload) {
        const DWORD err = GetLastError();
        CloseHandle(mapping);
        return err;
    }
    std::memset(payload, 0, sizeof(*payload));
    payload->version = kDumpJobVersion;
    payload->size = sizeof(DumpJobPayload);
    payload->pid = GetCurrentProcessId();
    payload->tid = tid;
    payload->moveFlags = moveFlags;
    if (fault && fault->ExceptionRecord && fault->ContextRecord) {
        payload->hasException = 1;
        payload->exceptionRecord = *fault->ExceptionRecord;
        payload->exceptionRecord.ExceptionRecord = nullptr;
        payload->contextRecord = *fault->ContextRecord;
    }
    std::wcsncpy(payload->dumpPath, path.c_str(), std::size(payload->dumpPath) - 1);
    std::wcsncpy(payload->tempPath, temp.c_str(), std::size(payload->tempPath) - 1);
    if (note) std::strncpy(payload->note, note, std::size(payload->note) - 1);
    UnmapViewOfFile(payload);

    SIZE_T attrSize = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<unsigned char> attrBuffer(attrSize);
    auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuffer.data());
    if (!InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize)) {
        const DWORD err = GetLastError();
        CloseHandle(mapping);
        return err;
    }

    HANDLE inheritedHandles[] = {mapping};
    if (!UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                   inheritedHandles, sizeof(inheritedHandles), nullptr, nullptr)) {
        const DWORD err = GetLastError();
        DeleteProcThreadAttributeList(attrList);
        CloseHandle(mapping);
        return err;
    }

    STARTUPINFOEXW si{};
    si.StartupInfo.cb = sizeof(si);
    si.lpAttributeList = attrList;

    std::wstring cmdLine = dumperCommandPrefix +
                           std::to_wstring(static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(mapping)));

    const wchar_t* const workingDir = dumperWorkingDirectory.empty() ? nullptr : dumperWorkingDirectory.c_str();
    const DWORD baseFlags = EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW | ABOVE_NORMAL_PRIORITY_CLASS;
    PROCESS_INFORMATION pi{};
    // 优先脱离父进程作业对象，防止宿主崩溃或退出时系统连带终止转储子进程
    // Prefer breaking away from the parent's job object so the system does not terminate the dumper when the host crashes or exits
    BOOL created = CreateProcessW(
        dumperApplication.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
        baseFlags | CREATE_BREAKAWAY_FROM_JOB,
        nullptr, workingDir, &si.StartupInfo, &pi);
    DWORD createErr = created ? ERROR_SUCCESS : GetLastError();
    if (!created && createErr == ERROR_ACCESS_DENIED) {
        // 作业对象不允许脱离时退回默认创建标志，避免 CreateProcessW 直接失败
        // Fall back to the default creation flags when the job object disallows breakaway so CreateProcessW does not fail outright
        created = CreateProcessW(
            dumperApplication.c_str(), cmdLine.data(), nullptr, nullptr, TRUE,
            baseFlags,
            nullptr, workingDir, &si.StartupInfo, &pi);
        createErr = created ? ERROR_SUCCESS : GetLastError();
    }
    DeleteProcThreadAttributeList(attrList);
    CloseHandle(mapping);
    if (!created) return createErr;

    if (launchedOut) *launchedOut = true;
    const DWORD wait = WaitForSingleObject(pi.hProcess, timeoutMs);
    DWORD result = ERROR_SUCCESS;
    if (wait == WAIT_OBJECT_0) {
        if (!GetExitCodeProcess(pi.hProcess, &result)) result = GetLastError();
    } else {
        // 子进程超时时主动终止，防止后台转储线程永久阻塞
        // Terminate a timed-out child process so the dump worker thread never wedges indefinitely
        TerminateProcess(pi.hProcess, ERROR_TIMEOUT);
        result = ERROR_TIMEOUT;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return result;
}

DWORD SaveDump(const std::wstring& path, const std::wstring& temp, const char* note,
               DWORD tid, const EXCEPTION_POINTERS* fault, DWORD moveFlags,
               bool allowInProcessFallback, DWORD timeoutMs) {
    if (!dumperApplication.empty()) {
        bool launched = false;
        const DWORD err = SaveDumpOutOfProcess(path, temp, note, tid, fault, moveFlags, timeoutMs, &launched);
        if (err == ERROR_SUCCESS || !allowInProcessFallback) return err;
        // 独立转储进程被系统提前终止或失败时，对致命崩溃启用进程内兜底保存
        // When the out-of-process dumper is terminated by the system or fails, fall back to in-process saving for fatal crashes
        LogWarn("Out-of-process crash dumper failed (launched=%d win32_error=%lu); falling back to in-process dump",
                launched ? 1 : 0, err);
    } else if (!dumperMissingLogged) {
        dumperMissingLogged = true;
        LogWarn("Out-of-process crash dumper launcher unavailable; non-fatal dumps skipped to avoid stutter");
    }
    if (allowInProcessFallback) {
        return SaveDumpFallbackInProcess(path, temp, note, tid, fault, moveFlags);
    }
    return ERROR_FILE_NOT_FOUND;
}

void CaptureWindowHang(WindowEpisode& episode, ULONGLONG elapsed) {
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    wchar_t timestamp[48];
    swprintf_s(timestamp, L"%04u%02u%02u-%02u%02u%02u-%03uZ", utc.wYear, utc.wMonth, utc.wDay,
               utc.wHour, utc.wMinute, utc.wSecond, utc.wMilliseconds);
    const auto base = hangPrefix + timestamp;
    episode.logPath = base + L".log";
    CaptureCpuBaseline(episode);
    FILE* log = _wfsopen(episode.logPath.c_str(), L"wb", _SH_DENYWR);
    if (log) {
        std::fprintf(log, "window_unresponsive utc=%ls pid=%lu tid=%lu hwnd=%p elapsed_ms=%llu\n", timestamp,
                     GetCurrentProcessId(), episode.tid, static_cast<void*>(episode.window), elapsed);
        std::fflush(log);
        WriteWaitChain(log, episode.tid);
        std::fflush(log);
        WriteThreadOwners(log);
        std::fflush(log);
    }
    const auto path = base + L".dmp";
    char note[96];
    sprintf_s(note, "trigger=window-hang thread_id=%lu elapsed_ms=%llu", episode.tid, elapsed);
    // 窗口卡死转储仅允许独立进程执行，避免进程内 MiniDumpWriteDump 冻结全进程加剧卡顿
    // Window-hang dumps run strictly out-of-process so in-process MiniDumpWriteDump never freezes the process and worsens the stall
    const auto error = SaveDump(path, path + L".tmp", note, episode.tid, nullptr, 0, false, 10000);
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
            if (FILE* log = _wfsopen(episode.logPath.c_str(), L"r+b", _SH_DENYWR)) {
                if (!_fseeki64(log, 0, SEEK_END))
                    std::fprintf(log, "window_responding observed_duration_ms=%llu\n", end - episode.since);
                WriteCpuDelta(log, episode, end - episode.since);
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
        // 在工作线程中生成唯一文件名，确保异常线程的 Submit() 不做堆分配
        // Build unique file names on the worker thread so Submit() on the faulting thread performs zero heap allocations
        if (req.used) {
            try {
                SYSTEMTIME utc{};
                GetSystemTime(&utc);
                wchar_t stamp[64];
                const unsigned long sequence = ++g_dumpSequence;
                swprintf_s(stamp, L"-%04u%02u%02u-%02u%02u%02u-%03uZ-%lu",
                           utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond,
                           utc.wMilliseconds, sequence);
                req.path = req.base + stamp + L".dmp";
                req.temp = req.path + L".tmp";
            } catch (...) {
                // 分配失败时保留原路径，至少保证转储仍能写出
                // Keep the original path when allocation fails so the dump can still be written
            }
        }
        req.used = true;
        EXCEPTION_POINTERS ep{&req.record, &req.context};
        char note[96];
        sprintf_s(note, "trigger=%ls thread_id=%lu", suffix[kind], req.tid);
        const bool allowFallback = (kind == Unhandled);
        const DWORD timeoutMs = (kind == Unhandled) ? 15000 : 10000;
        SaveDump(req.path, req.temp, note, req.tid, kind == CallbackTimeout ? nullptr : &ep,
                 MOVEFILE_REPLACE_EXISTING, allowFallback, timeoutMs);
        SetEvent(req.done);
        // 转储完成后释放 claim，允许同类后续请求进入；done 由下一次提交方在 claim 成功后复位。
        // Release the claim once the dump completes so later same-kind requests can proceed; the next submitter resets done after a successful claim.
        InterlockedExchange(&req.claimed, 0);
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
    dumperApplication.clear();
    dumperCommandPrefix.clear();
    dumperWorkingDirectory.clear();
    dumperMissingLogged = false;
}

void Submit(Kind kind, DWORD tid, EXCEPTION_POINTERS* ep) {
    // 异常可能发生在初始化、卸载或转储线程内部。避免在这些路径上等待自身。
    // Exceptions can occur during setup, teardown or inside the writer. Avoid waiting on ourselves in those paths.
    if (!TryAcquireSRWLockShared(&lifetime)) return;
    auto& req = requests[kind];
    if (worker && GetCurrentThreadId() != workerId && !InterlockedCompareExchange(&req.claimed, 1, 0)) {
        // claim 成功后独占该请求槽：先复位上一轮的完成事件，再写入本轮 POD 数据，不做堆分配
        // After a successful claim the slot is exclusively owned: reset the previous round's completion event first, then copy POD data with zero heap allocations
        ResetEvent(req.done);
        req.tid = tid;
        if (ep) {
            req.record = *ep->ExceptionRecord;
            req.record.ExceptionRecord = nullptr;
            req.context = *ep->ContextRecord;
        }
        SetEvent(req.ready);
        // 在有限时间内保留异常线程的栈，回调超时报告由后台线程异步完成。
        // Keep the faulting stack live for a bounded interval. A watchdog request is entirely asynchronous.
        // 未处理异常等待时间需覆盖独立转储超时与进程内兜底耗时，避免异常线程过早返回导致系统终止进程而打断转储
        // The unhandled-exception wait must cover both the out-of-process dump timeout and any in-process fallback so the OS does not terminate the process mid-dump
        if (ep) WaitForSingleObject(req.done, kind == Unhandled ? 20000 : 1000);
    }
    ReleaseSRWLockShared(&lifetime);
}
}

namespace {

// 忽略大小写比较且不做堆分配：这些判断发生在其他线程被挂起期间。
// Case-insensitive comparison with no heap allocation; these checks run while other threads are suspended.
bool EqualsIgnoreCase(std::wstring_view left, std::wstring_view right) {
    if (left.size() != right.size()) return false;
    for (std::size_t i = 0; i < left.size(); ++i) {
        if (std::towlower(left[i]) != std::towlower(right[i])) return false;
    }
    return true;
}

bool StartsWithIgnoreCase(std::wstring_view text, std::wstring_view prefix) {
    return text.size() >= prefix.size() && EqualsIgnoreCase(text.substr(0, prefix.size()), prefix);
}

} // namespace

bool IsThreadStartModule(std::wstring_view name) {
    // 线程启动链固定经过 ntdll、kernel32 与 CRT 运行时，真正的归属模块在其上层。
    // The thread start chain always runs through ntdll, kernel32 and the CRT runtime, and the real owner module sits above them.
    static constexpr std::wstring_view kExact[] = {
        L"ntdll.dll", L"kernel32.dll", L"kernelbase.dll", L"ucrtbase.dll",
        L"msvcp_win.dll", L"msvcrt.dll", L"vcruntime140.dll"};
    for (const auto candidate : kExact) {
        if (EqualsIgnoreCase(name, candidate)) return true;
    }
    return StartsWithIgnoreCase(name, L"msvcp140") || StartsWithIgnoreCase(name, L"vcruntime140");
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
        ResolveOutOfProcessLauncher(dumperApplication, dumperCommandPrefix, dumperWorkingDirectory);
        dumperMissingLogged = false;
        stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        retentionEvent = CreateEventW(nullptr, FALSE, TRUE, nullptr);
        bool ready = stopEvent && retentionEvent;
        try {
            retentionBase = logBase && *logBase ? logBase : L"CrimsonModMenu";
            const auto prefix = retentionBase.wstring() +
                                L"-crash-" + std::to_wstring(GetCurrentProcessId()) + L"-";
            hangPrefix = prefix + L"window-hang-";
            gameWindow = window;
            for (int i = 0; i < Count && ready; ++i) {
                auto& req = requests[i];
                req.base = prefix + suffix[i];
                req.path = req.base + L".dmp";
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

DWORD RunOutOfProcessDumpJob(const wchar_t* commandLine) {
    const HANDLE mapping = ParseMappingHandle(commandLine);
    if (!mapping) return ERROR_INVALID_PARAMETER;

    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, sizeof(DumpJobPayload));
    if (!view) {
        const DWORD err = GetLastError();
        CloseHandle(mapping);
        return err ? err : ERROR_INVALID_HANDLE;
    }

    DumpJobPayload job{};
    std::memcpy(&job, view, sizeof(job));
    UnmapViewOfFile(view);
    CloseHandle(mapping);

    if (job.version != kDumpJobVersion ||
        job.size != sizeof(DumpJobPayload) ||
        job.pid == 0 ||
        job.dumpPath[0] == L'\0' ||
        job.tempPath[0] == L'\0') {
        return ERROR_INVALID_DATA;
    }

    job.dumpPath[std::size(job.dumpPath) - 1] = L'\0';
    job.tempPath[std::size(job.tempPath) - 1] = L'\0';
    return ExecuteDumpJob(job);
}
}
