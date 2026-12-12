// 宿主性能诊断与模组文件命名空间：帧节拍窗口、叠加层耗时分位、图表采样、命名空间路径校验与文件读写
// Host performance diagnostics and the per-mod file namespace: frame pacing windows, overlay timing percentiles, chart sampling, namespace path validation and file reads/writes
#include "test_api_access.h"
#include "crimson_mod_menu_api.h"
#include "core/cmm_diagnostics.h"
#include "core/cmm_environment.h"
#include "mod_discovery/cmm_charts.h"
#include "mod_discovery/cmm_mod_persistence.h"

#include <windows.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

#define DIAG_CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Diagnostics check failed at %d: %s\n", __LINE__, #condition); return 1; } } while (false)

// 宽字符路径转 UTF-8，导入接口按 UTF-8 接收源路径
// Wide path to UTF-8; the import API receives source paths as UTF-8
std::string NarrowUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// 命名空间内的存在性检查：与宿主 FileExists API 使用同一条路径解析
// Existence check inside the namespace using the same path resolution as the host FileExists API
bool NamespaceFileExists(const std::string& mod_id, const char* relative) {
    std::wstring path;
    return cmm::ModFilePath(mod_id, relative, &path) && GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

// 关闭诊断时热路径必须完全不采样
// Diagnostics-off must sample nothing on the hot path
int TestDiagnosticsDisabledIsFree() {
    using namespace cmm;
    Diagnostics& diag = Diagnostics::Instance();
    diag.SetEnabled(false);
    diag.Tick(7u, 0.016f);
    diag.RecordOverlayCallback("mod_off", "layer_off", 120, 1000);
    FrameTimingSummary frame{};
    diag.SnapshotFrame(&frame);
    DIAG_CHECK(frame.frames == 0 && frame.presented_frames == 0 && frame.average_fps == 0.0);
    std::vector<OverlayLayerTiming> layers;
    diag.SnapshotOverlay(&layers);
    DIAG_CHECK(layers.empty());
    return 0;
}

// 帧节拍窗口：帧数、平均/最差帧时间与以此换算的帧率
// Frame pacing window: sample count, average/worst frame time and the frame rates derived from them
int TestDiagnosticsFrameWindow() {
    using namespace cmm;
    Diagnostics& diag = Diagnostics::Instance();
    diag.SetEnabled(true);
    for (int i = 0; i < 10; ++i) diag.Tick(static_cast<std::uint64_t>(i + 1), i == 5 ? 0.050f : 0.010f);
    FrameTimingSummary frame{};
    diag.SnapshotFrame(&frame);
    DIAG_CHECK(frame.frames == 10);
    DIAG_CHECK(frame.presented_frames == 10);
    DIAG_CHECK(std::fabs(frame.average_ms - 14.0) < 1e-6);
    DIAG_CHECK(std::fabs(frame.maximum_ms - 50.0) < 1e-6);
    DIAG_CHECK(std::fabs(frame.average_fps - 1000.0 / 14.0) < 1e-3);
    // 最慢的一帧给出最低帧率，最快的一帧给出最高帧率
    // The slowest frame gives the minimum frame rate and the fastest frame the maximum
    DIAG_CHECK(std::fabs(frame.minimum_fps - 20.0) < 1e-3);
    DIAG_CHECK(std::fabs(frame.maximum_fps - 100.0) < 1e-3);

    // 非有限值与越界值不进入窗口
    // Non-finite and out-of-range values never enter the window
    diag.Tick(11u, std::nanf(""));
    diag.Tick(12u, -0.5f);
    diag.Tick(13u, 5.0f);
    diag.SnapshotFrame(&frame);
    DIAG_CHECK(frame.frames == 10);
    return 0;
}

// 叠加层耗时：回调计数、最近值、中位数、p95 与最大值，以及每层独立统计
// Overlay timing: callback count, last value, median, p95, max and per-layer independence
int TestDiagnosticsOverlayWindow() {
    using namespace cmm;
    Diagnostics& diag = Diagnostics::Instance();
    diag.SetEnabled(true);
    for (const std::int64_t ms : {1, 2, 3, 4}) diag.RecordOverlayCallback("mod_a", "layer_a", ms, 1000);
    diag.RecordOverlayCallback("mod_b", "layer_b", 2500, 1000);
    diag.RecordOverlayCallback("mod_a", "layer_a", -5, 1000);
    diag.RecordOverlayCallback("mod_a", "layer_a", 5, 0);
    std::vector<OverlayLayerTiming> layers;
    diag.SnapshotOverlay(&layers);
    DIAG_CHECK(layers.size() == 2);
    const OverlayLayerTiming* a = nullptr;
    for (const auto& layer : layers) {
        if (layer.layer_id == "layer_a") a = &layer;
    }
    DIAG_CHECK(a != nullptr);
    DIAG_CHECK(a->callbacks == 4);
    DIAG_CHECK(std::fabs(a->last_ms - 4.0) < 1e-9);
    DIAG_CHECK(std::fabs(a->min_ms - 1.0) < 1e-9);
    DIAG_CHECK(std::fabs(a->max_ms - 4.0) < 1e-9);
    DIAG_CHECK(std::fabs(a->median_ms - 2.5) < 1e-9);
    DIAG_CHECK(a->p95_ms >= 3.5 && a->p95_ms <= 4.0);

    // 周期夹紧在 10..600 秒
    // The period clamps to 10..600 seconds
    diag.SetPeriodSeconds(1);
    DIAG_CHECK(diag.PeriodSeconds() == 10);
    diag.SetPeriodSeconds(9999);
    DIAG_CHECK(diag.PeriodSeconds() == 600);
    diag.SetPeriodSeconds(60);
    DIAG_CHECK(diag.PeriodSeconds() == 60);

    // 聚合写出后窗口清空，图表 sink 仍可再次收到采样
    // The aggregate flush clears the window while the chart sink keeps receiving samples
    int sinkCalls = 0;
    float lastFps = -1.0f;
    float lastAvgMs = -1.0f;
    float lastWorstMs = -1.0f;
    diag.SetChartSink([&](float average_fps, float average_ms, float worst_ms) {
        ++sinkCalls;
        lastFps = average_fps;
        lastAvgMs = average_ms;
        lastWorstMs = worst_ms;
    });
    diag.FlushAggregate("unit_test_pre");
    // 图表采样有 250ms 上限间隔，等待越过该间隔后单个采样即可确定窗口读数
    // Chart sampling is spaced by up to 250 ms, so wait past it and let one sample define the window reading
    Sleep(300);
    diag.Tick(21u, 0.020f);
    DIAG_CHECK(sinkCalls >= 1);
    DIAG_CHECK(std::fabs(lastFps - 50.0) < 0.5);
    DIAG_CHECK(std::fabs(lastAvgMs - 20.0) < 0.5);
    DIAG_CHECK(std::fabs(lastWorstMs - 20.0) < 0.5);

    // 逐层 sink：只推送毫秒值，未注册的层不再推送
    // The per-layer sink only pushes milliseconds and stops pushing for unmapped layers
    int layerPushes = 0;
    std::string lastLayer;
    float lastLayerMs = -1.0f;
    diag.SetOverlaySink([&](const char* mod_id, const char* layer_id, float milliseconds) {
        ++layerPushes;
        lastLayer = std::string(mod_id) + "/" + layer_id;
        lastLayerMs = milliseconds;
    });
    diag.RecordOverlayCallback("chart_mod", "chart_layer", 1500, 1000000);
    DIAG_CHECK(layerPushes == 1);
    DIAG_CHECK(lastLayer == "chart_mod/chart_layer");
    DIAG_CHECK(std::fabs(lastLayerMs - 1.5) < 1e-6);
    // 同一层在 250 毫秒的限速窗口内不重复推送
    // The same layer is not pushed twice inside the 250 ms rate limit window
    diag.RecordOverlayCallback("chart_mod", "chart_layer", 1500, 1000000);
    DIAG_CHECK(layerPushes == 1);
    diag.SetOverlaySink(nullptr);

    diag.FlushAggregate("unit_test");
    diag.SnapshotOverlay(&layers);
    DIAG_CHECK(layers.empty());
    FrameTimingSummary frame{};
    diag.SnapshotFrame(&frame);
    DIAG_CHECK(frame.frames == 0);
    diag.SetChartSink(nullptr);
    diag.SetEnabled(false);
    return 0;
}

// 图表采样落到宿主自己的曲线：两次 Push 后两条曲线各有一个采样
// Chart samples land in the host's own curves: after two pushes each curve holds one sample
int TestDiagnosticsChartSinkWiring() {
    using namespace cmm;
    auto& charts = ChartStore::Instance();
    static CrimsonChartSeries series[2]{};
    static CrimsonChart chart{};
    series[0].label = "FPS";
    series[0].capacity = 16;
    series[1].label = "ms";
    series[1].capacity = 16;
    chart.struct_size = sizeof(CrimsonChart);
    chart.kind = CRIMSON_CHART_LINE;
    chart.flags = CRIMSON_CHART_FIXED_Y_MIN;
    chart.y_min = 0.0f;
    chart.value_format = "%.1f";
    chart.series = series;
    chart.series_count = 2;
    bool layoutChanged = false;
    DIAG_CHECK(charts.Set("diag_test", "Diagnostics", "Diagnostics.FpsChart", &chart, layoutChanged));
    DIAG_CHECK(charts.Push("diag_test", "Diagnostics", "Diagnostics.FpsChart", 0, 59.5f));
    DIAG_CHECK(charts.Push("diag_test", "Diagnostics", "Diagnostics.FpsChart", 1, 16.8f));
    DIAG_CHECK(!charts.Push("diag_test", "Diagnostics", "Diagnostics.FpsChart", 2, 1.0f));
    const auto entry = charts.Find("diag_test", "Diagnostics", "Diagnostics.FpsChart");
    DIAG_CHECK(entry != nullptr);
    ChartSnapshot snapshot;
    entry->Snapshot(snapshot);
    DIAG_CHECK(snapshot.series.size() == 2);
    DIAG_CHECK(snapshot.series[0].values.size() == 1 && std::fabs(snapshot.series[0].values[0] - 59.5f) < 1e-6);
    DIAG_CHECK(snapshot.series[1].values.size() == 1 && std::fabs(snapshot.series[1].values[0] - 16.8f) < 1e-6);
    DIAG_CHECK(charts.Set("diag_test", "Diagnostics", "Diagnostics.FpsChart", nullptr, layoutChanged));
    DIAG_CHECK(layoutChanged);
    return 0;
}

// 占用采样节流：第一次推送不受一秒阈值约束，紧接着的一帧必须被丢弃
// Usage sampling throttle: the first push is never held back by the one-second threshold and the very next frame must be dropped
int TestDiagnosticsUsageSinkThrottle() {
    using namespace cmm;
    Diagnostics& diag = Diagnostics::Instance();
    static int calls = 0;
    calls = 0;
    diag.SetUsageSink([] { ++calls; });
    // 等过一次节流窗口，保证后面的首帧采样一定被接受
    // Wait out one throttle window so the first sample below is certainly accepted
    for (int waited = 0; waited < 300 && calls == 0; ++waited) {
        diag.TickUsage();
        if (calls == 0) Sleep(10);
    }
    DIAG_CHECK(calls == 1);
    diag.TickUsage();
    DIAG_CHECK(calls == 1);
    // 一秒之后再次采样应恢复推送
    // After one second sampling resumes
    for (int waited = 0; waited < 300 && calls == 1; ++waited) {
        Sleep(10);
        diag.TickUsage();
    }
    DIAG_CHECK(calls == 2);
    diag.SetUsageSink(nullptr);
    diag.TickUsage();
    DIAG_CHECK(calls == 2);
    return 0;
}

// 实时占用读数：可用时落在 0 到 100 之间，内存已用量不超过总量，游戏进程占用不超过整机
// Live utilisation readings: they stay within 0 to 100 when available, used memory never exceeds the total, and the game
// process never reports more than the whole machine
int TestLiveUsageReadings() {
    using namespace cmm;
    const auto& memory = GetLiveMemoryUsage();
    DIAG_CHECK(memory.ram_total_mib == 0 || memory.ram_used_mib <= memory.ram_total_mib);
    DIAG_CHECK(memory.vram_total_mib == 0 || memory.vram_used_mib <= memory.vram_total_mib);
    // 本进程就在测试进程里，工作集必然大于零，且不会超过整机已用内存。
    // The tested process is this one, so its working set is always positive and never exceeds machine-wide usage.
    DIAG_CHECK(memory.process_ram_used_mib > 0);
    DIAG_CHECK(memory.ram_used_mib == 0 || memory.process_ram_used_mib <= memory.ram_used_mib);
    DIAG_CHECK(memory.vram_total_mib == 0 || memory.process_vram_used_mib <= memory.vram_total_mib);
    const auto& usage = GetLiveUsage();
    DIAG_CHECK(!usage.cpu_available || (usage.cpu_percent >= 0.0f && usage.cpu_percent <= 100.0f));
    DIAG_CHECK(!usage.gpu_available || (usage.gpu_percent >= 0.0f && usage.gpu_percent <= 100.0f));
    DIAG_CHECK(!usage.process_cpu_available || (usage.process_cpu_percent >= 0.0f && usage.process_cpu_percent <= 100.0f));
    DIAG_CHECK(!usage.process_gpu_available || (usage.process_gpu_percent >= 0.0f && usage.process_gpu_percent <= 100.0f));
    return 0;
}

// 命名空间路径：拒绝绝对路径、盘符与上跳段，接受嵌套相对路径并建立所在目录
// Namespace paths: absolute paths, drive letters and parent segments are rejected; nested relative paths create their folder and resolve inside the mod data directory
int TestManagedFileNamespace() {
    using namespace cmm;
    std::wstring path;
    DIAG_CHECK(!ModFilePath("ns_test", "", &path));
    DIAG_CHECK(!ModFilePath("ns_test", "C:/Windows/win.ini", &path));
    DIAG_CHECK(!ModFilePath("ns_test", "\\absolute.ini", &path));
    DIAG_CHECK(!ModFilePath("ns_test", "deep/../escape.ini", &path));
    DIAG_CHECK(ModFilePath("ns_test", "nested/notes.txt", &path));
    DIAG_CHECK(path.find(L"ns_test") != std::wstring::npos);

    std::wstring dir;
    DIAG_CHECK(ModDataDirectoryPath("ns_test", &dir));
    DIAG_CHECK(GetFileAttributesW(dir.c_str()) == FILE_ATTRIBUTE_DIRECTORY);

    // 写入、读回、定位与尺寸：句柄交给 Win32 分块读写，与 API 暴露的用法一致
    // Write, read back, seek and size: the handle feeds Win32 chunked I/O exactly as the public API exposes it
    const std::uint32_t kWrite = CRIMSON_FILE_READ | CRIMSON_FILE_WRITE | CRIMSON_FILE_CREATE | CRIMSON_FILE_TRUNCATE;
    void* handle = ModFileOpen("ns_test", "nested/notes.txt", kWrite);
    DIAG_CHECK(handle != nullptr);
    const std::string payload = "crimson-route-namespace";
    {
        DWORD written = 0;
        DIAG_CHECK(WriteFile(static_cast<HANDLE>(handle), payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) != 0);
        DIAG_CHECK(written == payload.size());
        DIAG_CHECK(FlushFileBuffers(static_cast<HANDLE>(handle)) != 0);
        LARGE_INTEGER size{};
        DIAG_CHECK(GetFileSizeEx(static_cast<HANDLE>(handle), &size) != 0);
        DIAG_CHECK(size.QuadPart == static_cast<LONGLONG>(payload.size()));
    }
    CloseHandle(static_cast<HANDLE>(handle));

    handle = ModFileOpen("ns_test", "nested/notes.txt", CRIMSON_FILE_READ);
    DIAG_CHECK(handle != nullptr);
    char buffer[64]{};
    {
        DWORD read = 0;
        DIAG_CHECK(ReadFile(static_cast<HANDLE>(handle), buffer, static_cast<DWORD>(sizeof(buffer)), &read, nullptr) != 0);
        DIAG_CHECK(read == payload.size());
        DIAG_CHECK(payload == std::string(buffer, payload.size()));
        LARGE_INTEGER distance{};
        distance.QuadPart = 7;
        DIAG_CHECK(SetFilePointerEx(static_cast<HANDLE>(handle), distance, nullptr, FILE_BEGIN) != 0);
        char tail[16]{};
        DWORD tailRead = 0;
        DIAG_CHECK(ReadFile(static_cast<HANDLE>(handle), tail, static_cast<DWORD>(sizeof(tail)), &tailRead, nullptr) != 0);
        DIAG_CHECK(tailRead == payload.size() - 7);
        DIAG_CHECK(std::string(tail, tailRead) == payload.substr(7));
    }
    CloseHandle(static_cast<HANDLE>(handle));

    // 追加模式从末尾写入，不会覆盖已有内容
    // Append mode writes at the end instead of overwriting
    handle = ModFileOpen("ns_test", "nested/notes.txt", CRIMSON_FILE_READ | CRIMSON_FILE_WRITE | CRIMSON_FILE_APPEND);
    DIAG_CHECK(handle != nullptr);
    {
        DWORD written = 0;
        DIAG_CHECK(WriteFile(static_cast<HANDLE>(handle), "!", 1, &written, nullptr) != 0);
        LARGE_INTEGER size{};
        DIAG_CHECK(GetFileSizeEx(static_cast<HANDLE>(handle), &size) != 0);
        DIAG_CHECK(size.QuadPart == static_cast<LONGLONG>(payload.size() + 1));
    }
    CloseHandle(static_cast<HANDLE>(handle));

    // 原子替换与删除
    // Atomic replace and delete
    handle = ModFileOpen("ns_test", "nested/notes.tmp", kWrite);
    DIAG_CHECK(handle != nullptr);
    {
        DWORD written = 0;
        DIAG_CHECK(WriteFile(static_cast<HANDLE>(handle), "replaced", 8, &written, nullptr) != 0);
    }
    CloseHandle(static_cast<HANDLE>(handle));
    DIAG_CHECK(ModFileReplace("ns_test", "nested/notes.tmp", "nested/notes.txt"));
    DIAG_CHECK(!NamespaceFileExists("ns_test", "nested/notes.tmp"));
    DIAG_CHECK(ModFileDelete("ns_test", "nested/notes.txt"));
    DIAG_CHECK(!NamespaceFileExists("ns_test", "nested/notes.txt"));
    // 删除不存在的文件视为成功，避免调用方需要预检
    // Deleting a missing file succeeds so callers need no pre-check
    DIAG_CHECK(ModFileDelete("ns_test", "nested/notes.txt"));
    return 0;
}

// 旧文件导入：源文件是玩家目录下的绝对路径，overwrite 为 0 时保留已有目标
// Legacy import: the source is an absolute path in the player folder and an existing target is kept when overwrite is 0
int TestManagedFileLegacyImport() {
    using namespace cmm;
    std::wstring dir;
    DIAG_CHECK(ModDataDirectoryPath("ns_import", &dir));
    const std::wstring source = dir + L"\\legacy.ini";
    const std::string sourceUtf8 = NarrowUtf8(source);
    DIAG_CHECK(!sourceUtf8.empty());
    {
        const HANDLE file = CreateFileW(source.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        DIAG_CHECK(file != INVALID_HANDLE_VALUE);
        const char text[] = "Key=1\r\n";
        DWORD written = 0;
        DIAG_CHECK(WriteFile(file, text, sizeof(text) - 1, &written, nullptr) != 0);
        CloseHandle(file);
    }
    DIAG_CHECK(ModFileImportLegacy("ns_import", sourceUtf8.c_str(), "imported/settings.ini", true));
    DIAG_CHECK(NamespaceFileExists("ns_import", "imported/settings.ini"));
    DIAG_CHECK(!NamespaceFileExists("ns_import", "imported/missing.ini"));

    // overwrite 为 0 且目标已存在：不覆盖，但仍返回成功
    // overwrite 0 with an existing target: keep the target and still report success
    const std::uint32_t kWrite = CRIMSON_FILE_READ | CRIMSON_FILE_WRITE | CRIMSON_FILE_CREATE | CRIMSON_FILE_TRUNCATE;
    void* handle = ModFileOpen("ns_import", "imported/settings.ini", kWrite);
    DIAG_CHECK(handle != nullptr);
    {
        DWORD written = 0;
        DIAG_CHECK(WriteFile(static_cast<HANDLE>(handle), "Manual=1", 8, &written, nullptr) != 0);
    }
    CloseHandle(static_cast<HANDLE>(handle));
    DIAG_CHECK(ModFileImportLegacy("ns_import", sourceUtf8.c_str(), "imported/settings.ini", false));
    handle = ModFileOpen("ns_import", "imported/settings.ini", CRIMSON_FILE_READ);
    DIAG_CHECK(handle != nullptr);
    {
        char buffer[32]{};
        DWORD read = 0;
        DIAG_CHECK(ReadFile(static_cast<HANDLE>(handle), buffer, static_cast<DWORD>(sizeof(buffer)), &read, nullptr) != 0);
        DIAG_CHECK(read == 8);
        DIAG_CHECK(std::string(buffer, read) == "Manual=1");
    }
    CloseHandle(static_cast<HANDLE>(handle));
    DIAG_CHECK(ModFileDelete("ns_import", "imported/settings.ini"));
    DIAG_CHECK(ModFileDelete("ns_import", "legacy.ini"));
    return 0;
}

// 结束匿名命名空间。
// End the anonymous namespace.
}

// 旧版帧信息大小：到 frame_seconds 为止，加上尾部的对齐填充
// The older frame info size: up to frame_seconds, plus the trailing alignment padding
constexpr std::uint32_t kOlderFrameInfoSize = 40u;
static_assert(offsetof(CrimsonOverlayFrameInfo, frames_per_interval) + sizeof(std::uint32_t) == kOlderFrameInfoSize);

// 帧信息结构只追加字段：旧大小照旧成功且读不到新字段，新大小能读到插帧倍数，过小的大小被拒绝
// The frame info structure only appends fields: the older size still succeeds and cannot read the new fields, the
// newer size reads the frame generation multiplier, and a size below the first fields is refused
int TestOverlayFrameInfoCompatibility() {
    const auto& api = TestApi();
    DIAG_CHECK(api.get_overlay_frame_info != nullptr);
    // 旧调用方按旧大小调用：成功返回，追加的 flags 不被写入
    // An older caller passes the older size: it succeeds and the appended flags stay untouched
    CrimsonOverlayFrameInfo older{};
    older.struct_size = kOlderFrameInfoSize;
    older.flags = 0xFFFFFFFFu;
    DIAG_CHECK(api.get_overlay_frame_info(&older) == 1);
    DIAG_CHECK(older.flags == 0xFFFFFFFFu);
    CrimsonOverlayFrameInfo info{};
    info.struct_size = sizeof(info);
    DIAG_CHECK(api.get_overlay_frame_info(&info) == 1);
    // 没有帧生成层时倍数至少是 1，绝不会是 0
    // Without a frame generation layer the multiplier is at least 1, never 0
    DIAG_CHECK(info.frames_per_interval >= 1u);
    CrimsonOverlayFrameInfo truncated{};
    truncated.struct_size = 8;
    DIAG_CHECK(api.get_overlay_frame_info(&truncated) == 0);
    DIAG_CHECK(api.get_overlay_frame_info(nullptr) == 0);
    return 0;
}

int TestDiagnostics() {
    if (TestOverlayFrameInfoCompatibility() != 0) return 1;
    if (TestDiagnosticsDisabledIsFree() != 0) return 1;
    if (TestDiagnosticsFrameWindow() != 0) return 1;
    if (TestDiagnosticsOverlayWindow() != 0) return 1;
    if (TestDiagnosticsChartSinkWiring() != 0) return 1;
    if (TestDiagnosticsUsageSinkThrottle() != 0) return 1;
    return TestLiveUsageReadings();
}

int TestManagedFiles() {
    if (TestManagedFileNamespace() != 0) return 1;
    return TestManagedFileLegacyImport();
}
