#include "core/cmm_environment.h"
#include "core/cmm_background_task.h"

#include <windows.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>

// 本文件：诊断页运行环境快照实现 —— 系统版本、CPU、内存、显卡、显示模式与游戏可执行文件信息
// This file: implements the diagnostics environment snapshot — system version, CPU, memory, graphics adapter, display mode and game executable information

namespace cmm {
namespace {

// 被选中的首选显卡适配器，持有一次引用直到进程结束，用于实时显存占用查询
// The chosen preferred adapter, referenced once until process exit and reused for live VRAM queries
IDXGIAdapter3* g_preferred_adapter = nullptr;

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// 处理器名称来自注册表，与任务管理器显示一致
// The processor name comes from the registry and matches Task Manager
std::string ReadCpuName() {
    std::array<wchar_t, 512> value{};
    DWORD bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, value.data(), &bytes) != ERROR_SUCCESS) return {};
    std::wstring text(value.data());
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\0')) text.pop_back();
    return WideToUtf8(text);
}

// 真实 Windows 版本号来自 RtlGetVersion，不受应用程序清单影响
// The real Windows version comes from RtlGetVersion and ignores the application manifest
std::string ReadWindowsVersion() {
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    RTL_OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto rtl = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    if (!rtl || rtl(&info) != 0) return {};
    char text[64]{};
    std::snprintf(text, sizeof(text), "%lu.%lu build %lu", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
    return text;
}

// 首选显卡：跳过软件适配器，取显存最大的一个
// Preferred adapter: skip software devices and keep the one with the most VRAM
void ReadAdapter(std::string* model, std::uint64_t* vram_mib) {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return;
    std::uint64_t best = 0;
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        if (!adapter) continue;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            const std::uint64_t memory = desc.DedicatedVideoMemory / 1048576ull;
            if (memory >= best) {
                best = memory;
                if (model) *model = WideToUtf8(desc.Description);
                if (vram_mib) *vram_mib = memory;
                // 保留所选适配器的 IDXGIAdapter3 引用，供实时显存占用查询复用
                // Keep an IDXGIAdapter3 reference to the chosen adapter so live VRAM queries can reuse it
                IDXGIAdapter3* keep = nullptr;
                if (SUCCEEDED(adapter->QueryInterface(__uuidof(IDXGIAdapter3), reinterpret_cast<void**>(&keep))) && keep) {
                    if (g_preferred_adapter) g_preferred_adapter->Release();
                    g_preferred_adapter = keep;
                }
            }
        }
        adapter->Release();
    }
    factory->Release();
}

// 主显示器当前模式
// Current mode of the primary monitor
void ReadPrimaryDisplay(std::uint32_t* width, std::uint32_t* height, std::uint32_t* refresh_hz) {
    struct Scan {
        bool found = false;
        DEVMODEW mode{};
    } scan;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
        auto* scan = reinterpret_cast<Scan*>(param);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info) && (info.dwFlags & MONITORINFOF_PRIMARY) != 0) {
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
                scan->mode = mode;
                scan->found = true;
            }
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&scan));
    if (!scan.found) return;
    if (width) *width = scan.mode.dmPelsWidth;
    if (height) *height = scan.mode.dmPelsHeight;
    if (refresh_hz) *refresh_hz = scan.mode.dmDisplayFrequency;
}

// 游戏 EXE 的文件名与文件版本
// Game EXE file name and file version
void ReadGameExecutable(std::string* name, std::string* version) {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return;
    const std::wstring full(path.data(), length);
    if (name) {
        const std::size_t separator = full.find_last_of(L"\\/");
        *name = WideToUtf8(separator == std::wstring::npos ? full : full.substr(separator + 1));
    }
    if (!version) return;
    DWORD ignored = 0;
    const DWORD bytes = GetFileVersionInfoSizeW(full.c_str(), &ignored);
    if (bytes == 0) return;
    std::string data(bytes, '\0');
    if (!GetFileVersionInfoW(full.c_str(), 0, bytes, data.data())) return;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT infoBytes = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &infoBytes) || !info) return;
    char text[64]{};
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u",
                  HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                  HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    *version = text;
}

// 结束匿名命名空间。
// End the anonymous namespace.
}

const EnvironmentSnapshot& GetEnvironmentSnapshot() {
    static EnvironmentSnapshot snapshot;
    static std::once_flag once;
    // 只采集一次：DXGI 工厂与注册表读取都不适合每帧或每次重建页面时重复执行
    // Collect once: neither DXGI factory creation nor registry reads belong in a per-frame or per-rebuild path
    std::call_once(once, [] {
        snapshot.windows_version = ReadWindowsVersion();
        snapshot.cpu = ReadCpuName();
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (GlobalMemoryStatusEx(&memory)) {
            snapshot.ram_total_mib = memory.ullTotalPhys / 1048576ull;
            snapshot.ram_available_mib = memory.ullAvailPhys / 1048576ull;
        }
        ReadAdapter(&snapshot.gpu, &snapshot.vram_mib);
        ReadPrimaryDisplay(&snapshot.display_width, &snapshot.display_height, &snapshot.display_refresh_hz);
        ReadGameExecutable(&snapshot.game_exe, &snapshot.game_version);
    });
    return snapshot;
}

namespace {

// 整机专用显存占用来自 GPU Adapter Memory 计数器：按实例求和即可覆盖全部适配器。
// Machine-wide dedicated VRAM comes from the GPU Adapter Memory counters; summing every instance covers all adapters.
struct AdapterMemoryQuery {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    bool primed = false;
    bool failed = false;
    std::uint64_t retry_at = 0;
};

AdapterMemoryQuery g_adapter_memory;

bool OpenAdapterMemoryQuery(std::uint64_t now) {
    if (g_adapter_memory.counter) return true;
    if (g_adapter_memory.failed && now < g_adapter_memory.retry_at) return false;
    if (g_adapter_memory.query) {
        PdhCloseQuery(g_adapter_memory.query);
        g_adapter_memory.query = nullptr;
    }
    if (PdhOpenQueryW(nullptr, 0, &g_adapter_memory.query) != ERROR_SUCCESS) {
        g_adapter_memory.query = nullptr;
        g_adapter_memory.failed = true;
        g_adapter_memory.retry_at = now + 30000;
        return false;
    }
    if (PdhAddEnglishCounterW(g_adapter_memory.query, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0,
                              &g_adapter_memory.counter) != ERROR_SUCCESS) {
        PdhCloseQuery(g_adapter_memory.query);
        g_adapter_memory.query = nullptr;
        g_adapter_memory.counter = nullptr;
        g_adapter_memory.failed = true;
        g_adapter_memory.retry_at = now + 30000;
        return false;
    }
    g_adapter_memory.primed = false;
    g_adapter_memory.failed = false;
    return true;
}

// 第一次采样只建立基准；计数器不可用时返回 false，调用方保留 0 让曲线留空。
// The first sample only establishes the baseline; when the counters are unreadable the call reports false and the caller
// keeps zero so the curve stays empty instead of showing a wrong number.
bool ReadSystemVramMib(std::uint64_t now, std::uint64_t* out_mib) {
    *out_mib = 0;
    if (!OpenAdapterMemoryQuery(now)) return false;
    if (PdhCollectQueryData(g_adapter_memory.query) != ERROR_SUCCESS) return false;
    if (!g_adapter_memory.primed) {
        g_adapter_memory.primed = true;
        return false;
    }
    DWORD size = 0;
    DWORD count = 0;
    const PDH_STATUS first = PdhGetFormattedCounterArrayW(g_adapter_memory.counter, PDH_FMT_DOUBLE, &size, &count, nullptr);
    if (first != PDH_MORE_DATA || size == 0) return false;
    std::vector<unsigned char> buffer(static_cast<std::size_t>(size) + sizeof(PDH_FMT_COUNTERVALUE_ITEM_W));
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
    if (PdhGetFormattedCounterArrayW(g_adapter_memory.counter, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS) return false;
    // 若存在首选适配器 LUID，则优先统计该适配器的专用显存，避免核显与独显重复累加；未命中时回退全适配器求和。
    // Prefer matching the preferred adapter LUID to avoid summing integrated and discrete GPUs; fall back to summing all adapters if unmatched.
    wchar_t preferred_luid[64]{};
    if (g_preferred_adapter) {
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(g_preferred_adapter->GetDesc1(&desc))) {
            std::swprintf(preferred_luid, std::size(preferred_luid), L"luid_0x%08lX_0x%08lX",
                          static_cast<unsigned long>(desc.AdapterLuid.HighPart),
                          static_cast<unsigned long>(desc.AdapterLuid.LowPart));
        }
    }
    const auto matches_preferred_luid = [&](const wchar_t* name) {
        if (!name || preferred_luid[0] == L'\0') return false;
        const std::size_t needle_len = std::wcslen(preferred_luid);
        for (const wchar_t* p = name; *p; ++p) {
            if (_wcsnicmp(p, preferred_luid, needle_len) == 0) return true;
        }
        return false;
    };
    double matched_total = 0.0;
    double all_total = 0.0;
    for (DWORD i = 0; i < count; ++i) {
        const DWORD st = items[i].FmtValue.CStatus;
        if (st != PDH_CSTATUS_VALID_DATA && st != PDH_CSTATUS_NEW_DATA) continue;
        all_total += items[i].FmtValue.doubleValue;
        if (matches_preferred_luid(items[i].szName)) {
            matched_total += items[i].FmtValue.doubleValue;
        }
    }
    const double total = matched_total > 0.0 ? matched_total : all_total;
    if (total <= 0.0) return false;
    *out_mib = static_cast<std::uint64_t>(total / 1048576.0);
    return true;
}

} // namespace

const LiveMemoryUsage& GetLiveMemoryUsage() {
    static LiveMemoryUsage usage;
    static ULONGLONG sampled_at = 0;
    static std::mutex mutex;
    // 加锁只保护采样节流：互斥量无竞争时开销可忽略，避免任意线程同时查询适配器
    // The lock only guards sample throttling: an uncontended mutex is negligible here and keeps two threads from querying the adapter at once
    std::lock_guard<std::mutex> lock(mutex);
    const ULONGLONG now = GetTickCount64();
    if (sampled_at != 0 && now - sampled_at < 1000) return usage;
    sampled_at = now;

    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof(memory);
    if (GlobalMemoryStatusEx(&memory) && memory.ullTotalPhys > 0) {
        usage.ram_total_mib = memory.ullTotalPhys / 1048576ull;
        usage.ram_used_mib = usage.ram_total_mib - memory.ullAvailPhys / 1048576ull;
    }
    // 游戏自身的内存占用取工作集，与任务管理器“内存”一列一致。
    // The game's own memory reading uses the working set, matching the Memory column in Task Manager.
    PROCESS_MEMORY_COUNTERS_EX counters{};
    usage.process_ram_used_mib = 0;
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters), sizeof(counters)))
        usage.process_ram_used_mib = counters.WorkingSetSize / 1048576ull;

    usage.vram_total_mib = GetEnvironmentSnapshot().vram_mib;
    usage.vram_used_mib = 0;
    std::uint64_t systemVram = 0;
    if (ReadSystemVramMib(now, &systemVram)) usage.vram_used_mib = systemVram;
    // QueryVideoMemoryInfo 返回本进程在该适配器上的用量，正好是游戏自己占的那一份。
    // QueryVideoMemoryInfo reports this process's usage on that adapter, which is exactly the game's own share.
    usage.process_vram_used_mib = 0;
    if (g_preferred_adapter) {
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (SUCCEEDED(g_preferred_adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
            usage.process_vram_used_mib = info.CurrentUsage / 1048576ull;
    }
    return usage;
}

namespace {

// 内核时间包含空闲时间，因此忙时比例要再从总量里扣掉空闲增量。
// Kernel time already contains idle time, so the busy ratio subtracts the idle delta from the total delta.
struct CpuTimes {
    std::uint64_t idle = 0;
    std::uint64_t kernel = 0;
    std::uint64_t user = 0;
    bool valid = false;
};

bool ReadCpuTimes(CpuTimes* out) {
    FILETIME idle{}, kernel{}, user{};
    if (!GetSystemTimes(&idle, &kernel, &user)) return false;
    const auto join = [](const FILETIME& value) {
        return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
    };
    out->idle = join(idle);
    out->kernel = join(kernel);
    out->user = join(user);
    out->valid = true;
    return true;
}

// GPU Engine 计数器只取最忙引擎的占用，与任务管理器的整体 GPU 读数一致。
// The GPU Engine counters report the busiest engine, matching Task Manager's overall GPU reading.
struct GpuQuery {
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER counter = nullptr;
    bool primed = false;
    bool failed = false;
    std::uint64_t retry_at = 0;
};

GpuQuery g_gpu;

bool OpenGpuQuery(std::uint64_t now) {
    if (g_gpu.counter) return true;
    if (g_gpu.failed && now < g_gpu.retry_at) return false;
    if (g_gpu.query) {
        PdhCloseQuery(g_gpu.query);
        g_gpu.query = nullptr;
    }
    // 计数器路径用英文原名注册，非英文系统上同样可用。
    // Register the English counter path so non-English systems resolve it too.
    if (PdhOpenQueryW(nullptr, 0, &g_gpu.query) != ERROR_SUCCESS) {
        g_gpu.query = nullptr;
        g_gpu.failed = true;
        g_gpu.retry_at = now + 30000;
        return false;
    }
    if (PdhAddEnglishCounterW(g_gpu.query, L"\\GPU Engine(*)\\Utilization Percentage", 0, &g_gpu.counter) != ERROR_SUCCESS) {
        PdhCloseQuery(g_gpu.query);
        g_gpu.query = nullptr;
        g_gpu.counter = nullptr;
        g_gpu.failed = true;
        g_gpu.retry_at = now + 30000;
        return false;
    }
    g_gpu.primed = false;
    g_gpu.failed = false;
    return true;
}

// 实例名形如 pid_1234_luid_0x00000000_0x0000ABCD_phys_0_eng_0_engtype_3D，进程号就在开头。
// Instance names look like pid_1234_luid_0x00000000_0x0000ABCD_phys_0_eng_0_engtype_3D, with the process ID first.
bool InstanceBelongsToProcess(const wchar_t* name, DWORD process_id) {
    if (!name || wcsncmp(name, L"pid_", 4) != 0) return false;
    unsigned long parsed = 0;
    const wchar_t* digit = name + 4;
    for (; *digit >= L'0' && *digit <= L'9'; ++digit) {
        parsed = parsed * 10 + static_cast<unsigned long>(*digit - L'0');
        if (parsed > 0xFFFFFFFFul) return false;
    }
    return digit != name + 4 && parsed == process_id;
}

// 速率计数器需要两次采样；第一次只建立基准，返回不可读。
// Rate counters need two samples; the first only establishes the baseline and reports nothing readable.
// 同一次读取同时给出整机读数（最忙引擎）与游戏进程读数（该进程各引擎之和）。
// One read reports both the machine-wide value (busiest engine) and the game's own value (the sum of its engines).
bool ReadGpuPercent(std::uint64_t now, float* percent, float* process_percent) {
    *percent = 0.0f;
    *process_percent = 0.0f;
    if (!OpenGpuQuery(now)) return false;
    if (PdhCollectQueryData(g_gpu.query) != ERROR_SUCCESS) return false;
    if (!g_gpu.primed) {
        g_gpu.primed = true;
        return false;
    }
    DWORD size = 0;
    DWORD count = 0;
    const PDH_STATUS first = PdhGetFormattedCounterArrayW(g_gpu.counter, PDH_FMT_DOUBLE, &size, &count, nullptr);
    if (first != PDH_MORE_DATA || size == 0) return false;
    std::vector<unsigned char> buffer(static_cast<std::size_t>(size) + sizeof(PDH_FMT_COUNTERVALUE_ITEM_W));
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
    if (PdhGetFormattedCounterArrayW(g_gpu.counter, PDH_FMT_DOUBLE, &size, &count, items) != ERROR_SUCCESS) return false;
    const DWORD process_id = GetCurrentProcessId();
    // 整机 GPU 占用按引擎实例（去掉 pid_XXXX_ 前缀）累加各进程占比，再取最忙引擎，与任务管理器口径一致。
    // Machine-wide GPU usage sums all processes per engine (stripping the pid_XXXX_ prefix) and takes the busiest engine, matching Task Manager.
    std::unordered_map<std::wstring, double> engine_totals;
    double busiest = 0.0;
    double process_total = 0.0;
    for (DWORD i = 0; i < count; ++i) {
        const DWORD st = items[i].FmtValue.CStatus;
        if (st != PDH_CSTATUS_VALID_DATA && st != PDH_CSTATUS_NEW_DATA) continue;
        const double value = items[i].FmtValue.doubleValue;
        if (items[i].szName) {
            const wchar_t* engine_key = wcsstr(items[i].szName, L"luid_");
            if (engine_key) {
                const double engine_sum = (engine_totals[engine_key] += value);
                busiest = std::max(busiest, engine_sum);
            } else {
                busiest = std::max(busiest, value);
            }
            if (InstanceBelongsToProcess(items[i].szName, process_id)) process_total += value;
        } else {
            busiest = std::max(busiest, value);
        }
    }
    *percent = static_cast<float>(std::clamp(busiest, 0.0, 100.0));
    // 多个引擎各占一部分，合计后按 100% 封顶。
    // Several engines each contribute a share, so the sum is capped at 100%.
    *process_percent = static_cast<float>(std::clamp(process_total, 0.0, 100.0));
    return true;
}

// 进程 CPU 时间与整机口径一致：忙时增量除以（墙钟增量 × 核心数）。
// Process CPU time uses the machine-wide scale: the busy delta divided by (wall delta × core count).
struct ProcessCpuTimes {
    std::uint64_t kernel = 0;
    std::uint64_t user = 0;
    ULONGLONG wall = 0;
    bool valid = false;
};

bool ReadProcessCpuTimes(ProcessCpuTimes* out) {
    FILETIME creation{}, exit{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)) return false;
    const auto join = [](const FILETIME& value) {
        return (static_cast<std::uint64_t>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
    };
    out->kernel = join(kernel);
    out->user = join(user);
    out->wall = GetTickCount64();
    out->valid = true;
    return true;
}

unsigned ProcessorCount() {
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors ? info.dwNumberOfProcessors : 1;
}

} // namespace

const LiveUsage& GetLiveUsage() {
    static LiveUsage usage;
    static CpuTimes previous;
    static ProcessCpuTimes previous_process;
    static ULONGLONG sampled_at = 0;
    static std::mutex mutex;
    // 采样节流与查询对象共用一把锁，避免渲染线程与页面构建线程同时读写 PDH 查询。
    // One lock guards both the sample throttle and the query object, so the render and page-build threads never share a PDH query unsafely.
    std::lock_guard<std::mutex> lock(mutex);
    const ULONGLONG now = GetTickCount64();
    if (sampled_at != 0 && now - sampled_at < 1000) return usage;
    sampled_at = now;

    CpuTimes current;
    if (previous.valid && ReadCpuTimes(&current)) {
        const std::uint64_t total = (current.kernel - previous.kernel) + (current.user - previous.user);
        const std::uint64_t idle = current.idle - previous.idle;
        const std::uint64_t busy = total > idle ? total - idle : 0;
        usage.cpu_available = total != 0;
        usage.cpu_percent = total ? std::clamp(static_cast<float>(static_cast<double>(busy) * 100.0 / static_cast<double>(total)), 0.0f, 100.0f) : 0.0f;
    } else {
        current = {};
        ReadCpuTimes(&current);
        usage.cpu_available = false;
        usage.cpu_percent = 0.0f;
    }
    if (current.valid) previous = current;

    ProcessCpuTimes process_times;
    if (ReadProcessCpuTimes(&process_times)) {
        if (previous_process.valid) {
            const std::uint64_t busy = (process_times.kernel - previous_process.kernel) +
                                       (process_times.user - previous_process.user);
            const std::uint64_t wall = (process_times.wall - previous_process.wall) * 10000ull;
            const std::uint64_t total = wall * ProcessorCount();
            usage.process_cpu_available = total != 0;
            usage.process_cpu_percent = total ? std::clamp(static_cast<float>(
                static_cast<double>(busy) * 100.0 / static_cast<double>(total)), 0.0f, 100.0f) : 0.0f;
        } else {
            usage.process_cpu_available = false;
            usage.process_cpu_percent = 0.0f;
        }
        previous_process = process_times;
    }

    usage.gpu_available = ReadGpuPercent(now, &usage.gpu_percent, &usage.process_gpu_percent);
    // 进程 GPU 与整机 GPU 同源同一次采样，可读性一致。
    // The process GPU share comes from the same sample as the machine-wide value, so both are readable together.
    usage.process_gpu_available = usage.gpu_available;
    return usage;
}

namespace {

// 后台采样缓存：渲染线程只读这里的轻量快照，绝不直接调用 PDH 或 DXGI 查询。
// Background sample cache: the render thread reads only this lightweight snapshot and never runs PDH or DXGI queries directly.
struct LiveMetricsCache {
    std::mutex mutex;
    bool has_memory = false;
    bool has_usage = false;
    LiveMemoryUsage memory{};
    LiveUsage usage{};
    std::atomic<ULONGLONG> last_request_tick{0};
};

LiveMetricsCache& MetricsCache() {
    static auto* cache = new LiveMetricsCache;
    return *cache;
}

} // 匿名命名空间在此结束
// End of anonymous namespace

void RequestLiveMetricsSample() {
    auto& cache = MetricsCache();
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG prev = cache.last_request_tick.load(std::memory_order_acquire);
    if (prev != 0 && now - prev < 950) return;
    if (IsBackgroundLaneBusy(BackgroundLane::Diagnostics)) return;
    ULONGLONG expected = prev;
    if (!cache.last_request_tick.compare_exchange_strong(expected, now, std::memory_order_acq_rel)) return;
    RunBackgroundTask(BackgroundLane::Diagnostics, BackgroundApartment::Mta, [](bool) {
        const LiveMemoryUsage mem = GetLiveMemoryUsage();
        const LiveUsage use = GetLiveUsage();
        auto& c = MetricsCache();
        std::lock_guard<std::mutex> lock(c.mutex);
        c.memory = mem;
        c.usage = use;
        c.has_memory = true;
        c.has_usage = true;
    });
}

bool ReadCachedLiveMetrics(LiveMemoryUsage* out_memory, LiveUsage* out_usage) {
    auto& cache = MetricsCache();
    std::lock_guard<std::mutex> lock(cache.mutex);
    if (out_memory) *out_memory = cache.memory;
    if (out_usage) *out_usage = cache.usage;
    return cache.has_memory && cache.has_usage;
}

// 结束 cmm 命名空间。
// End the cmm namespace.
}

