// 回归验证：在途钩子、阻塞磁盘、超大文件和完整诊断窗口。
// Regression checks for active detours, blocked disk I/O, large files and complete diagnostic windows.
#include "test_api_access.h"
#include "core/cmm_config.h"
#include "core/cmm_diagnostics.h"
#include "core/cmm_diagnostics_text.h"
#include "core/cmm_mod_log.h"
#include "core/cmm_memory_scanner.h"
#include "mod_discovery/cmm_mod_persistence.h"
#include "mod_discovery/cmm_registry.h"
#include "overlay/hook/cmm_frame_stats.h"
#include "overlay/hook/cmm_function_hooks.h"
#include "overlay/hook/cmm_managed_hooks.h"
#include <MinHook.h>
#include <windows.h>
#include <winioctl.h>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <future>
#include <thread>

#define FIX_CHECK(value) do { if (!(value)) { std::printf("[FAIL] AuditFixes:%d: %s\n", __LINE__, #value); return 1; } } while (false)

namespace {
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value); }
};
using TargetFn = int(*)();
TargetFn g_original = nullptr;
HANDLE g_entered = nullptr, g_resume = nullptr;
const void* g_trampoline = nullptr;

__declspec(noinline) int WaitingDetour() {
    SetEvent(g_entered);
    WaitForSingleObject(g_resume, 5000);
    return cmm::scanner::IsExecutableMemory(g_trampoline) ? g_original() : -1;
}

int CheckRetiredHook() {
    auto* code = static_cast<unsigned char*>(VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    FIX_CHECK(code);
    struct Memory { void* p; ~Memory() { VirtualFree(p, 0, MEM_RELEASE); } } memory{code};
    const unsigned char instructions[]{0xB8, 42, 0, 0, 0, 0x90, 0x90, 0xC3};
    std::memcpy(code, instructions, sizeof(instructions));
    DWORD old = 0;
    FIX_CHECK(VirtualProtect(code, 4096, PAGE_EXECUTE_READ, &old));
    FlushInstructionCache(GetCurrentProcess(), code, sizeof(instructions));
    Handle entered{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, resume{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    FIX_CHECK(entered.value && resume.value);
    g_entered = entered.value;
    g_resume = resume.value;
    auto& hooks = cmm::hook::ManagedHookManager::Instance();
    CrimsonHookRequest request{sizeof(request), "retired", code, reinterpret_cast<void*>(&WaitingDetour),
                              reinterpret_cast<void**>(&g_original), 0, 0};
    const auto handle = hooks.Install("audit_detour", &request);
    FIX_CHECK(handle);
    cmm::hook::FunctionEntryDetour decoded{};
    FIX_CHECK(cmm::hook::DecodeFunctionEntryDetour(reinterpret_cast<const std::uint8_t*>(g_original), &decoded));
    g_trampoline = decoded.destination;
    int result = 0;
    std::thread caller([&] { result = reinterpret_cast<TargetFn>(code)(); });
    const bool active = WaitForSingleObject(entered.value, 5000) == WAIT_OBJECT_0;
    const bool removed = hooks.Remove("audit_detour", handle);
    const bool stopped = hooks.Shutdown();
    const auto uninitialized = MH_Uninitialize();
    const bool executable = cmm::scanner::IsExecutableMemory(g_trampoline);
    SetEvent(resume.value);
    caller.join();
    FIX_CHECK(active && removed && stopped && uninitialized == MH_OK && executable && result == 42);
    FIX_CHECK(reinterpret_cast<TargetFn>(code)() == 42);
    // 再次安装同一目标不能复用或覆盖旧 original 指针仍引用的代码。
    // Reinstalling the same target must not reuse code still referenced by a retired original pointer.
    const auto previous = g_original;
    const auto again = hooks.Install("audit_detour", &request);
    FIX_CHECK(again && previous() == 42);
    FIX_CHECK(cmm::hook::DecodeFunctionEntryDetour(reinterpret_cast<const std::uint8_t*>(g_original), &decoded));
    g_trampoline = decoded.destination;
    ResetEvent(entered.value);
    ResetEvent(resume.value);
    result = 0;
    std::thread shutdownCaller([&] { result = reinterpret_cast<TargetFn>(code)(); });
    const bool shutdownActive = WaitForSingleObject(entered.value, 5000) == WAIT_OBJECT_0;
    const bool shutdownSafe = hooks.Shutdown();
    const auto shutdownStatus = MH_Uninitialize();
    SetEvent(resume.value);
    shutdownCaller.join();
    FIX_CHECK(shutdownActive && shutdownSafe && shutdownStatus == MH_OK && result == 42 && previous() == 42);
    return 0;
}

int CheckAsyncLog() {
    auto& logs = cmm::ModLogStore::Instance();
    Handle entered{CreateEventW(nullptr, TRUE, FALSE, nullptr)}, resume{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    FIX_CHECK(entered.value && resume.value);
    logs.SetWriteBarrierForTesting(entered.value, resume.value);
    FIX_CHECK(logs.Log("audit_log", CRIMSON_LOG_INFO, nullptr, "first"));
    const bool blocked = WaitForSingleObject(entered.value, 5000) == WAIT_OBJECT_0;
    auto producer = std::async(std::launch::async, [&] { return logs.Log("audit_log", CRIMSON_LOG_INFO, nullptr, "second"); });
    const bool returned = producer.wait_for(std::chrono::milliseconds(500)) == std::future_status::ready;
    SetEvent(resume.value);
    const bool accepted = producer.get();
    FIX_CHECK(logs.Flush("audit_log"));
    logs.SetWriteBarrierForTesting(nullptr, nullptr);
    logs.CloseMod("audit_log");
    FIX_CHECK(blocked && returned && accepted);
    return 0;
}

int CheckLargeAppend() {
    const auto& api = TestApi();
    auto file = api.file_open("audit_large", "append.bin", CRIMSON_FILE_READ | CRIMSON_FILE_WRITE | CRIMSON_FILE_CREATE | CRIMSON_FILE_TRUNCATE);
    FIX_CHECK(file);
    Handle scope{static_cast<HANDLE>(file)};
    DWORD returned = 0;
    FIX_CHECK(DeviceIoControl(scope.value, FSCTL_SET_SPARSE, nullptr, 0, nullptr, 0, &returned, nullptr));
    FIX_CHECK(api.file_write(file, "HEAD", 4) == 4);
    constexpr std::int64_t size = 5ll * 1024 * 1024 * 1024 + 17;
    FIX_CHECK(api.file_seek(file, size, 0) && SetEndOfFile(scope.value));
    CloseHandle(scope.value);
    scope.value = nullptr;
    file = api.file_open("audit_large", "append.bin", CRIMSON_FILE_READ | CRIMSON_FILE_APPEND);
    scope.value = static_cast<HANDLE>(file);
    LARGE_INTEGER zero{}, position{};
    FIX_CHECK(file && SetFilePointerEx(scope.value, zero, &position, FILE_CURRENT) && position.QuadPart == size);
    FIX_CHECK(api.file_write(file, "TAIL", 4) == 4 && api.file_size(file) == size + 4);
    char bytes[4]{};
    FIX_CHECK(api.file_seek(file, 0, 0) && api.file_read(file, bytes, 4) == 4 && std::memcmp(bytes, "HEAD", 4) == 0);
    FIX_CHECK(api.file_seek(file, size, 0) && api.file_read(file, bytes, 4) == 4 && std::memcmp(bytes, "TAIL", 4) == 0);
    CloseHandle(scope.value);
    scope.value = nullptr;
    FIX_CHECK(api.file_delete("audit_large", "append.bin"));
    std::wstring directory;
    FIX_CHECK(cmm::ModDataDirectoryPath("audit_large", &directory));
    RemoveDirectoryW(directory.c_str());
    return 0;
}

int CheckFrameSnapshots() {
    cmm::hook::FrameStats stats;
    FIX_CHECK(!stats.Record(1, 2, 3, false, 1, 1000));
    FIX_CHECK(!stats.Record(1, 3, 3, true, 1, 1000));
    FIX_CHECK(stats.Read().index == 0);
    std::atomic<bool> done{false};
    std::thread publisher([&] {
        for (std::int64_t i = 1; i <= 50000; ++i) stats.Record(1, 3, 3, false, i * 16, 1000);
        done.store(true);
    });
    bool coherent = true;
    while (!done.load()) {
        const auto frame = stats.Read();
        if (!frame.index) continue;
        coherent &= frame.qpc == static_cast<std::int64_t>(frame.index * 16) && frame.frequency == 1000;
        coherent &= frame.index == 1 ? frame.seconds == 0 : std::fabs(frame.seconds - 0.016f) < 1e-6f;
    }
    publisher.join();
    FIX_CHECK(coherent && stats.Read().index == 50000);
    FIX_CHECK(stats.Record(2, 3, 3, false, 800016, 1000) && stats.Read().seconds == 0);
    return 0;
}

int CheckDiagnosticsWindow() {
    auto& diag = cmm::Diagnostics::Instance();
    diag.SetEnabled(false);
    diag.SetEnabled(true);
    diag.Tick(1, 0.5f);
    for (unsigned i = 2; i <= 301; ++i) diag.Tick(i, 0.016f);
    cmm::FrameTimingSummary summary{};
    diag.SnapshotFrame(&summary);
    FIX_CHECK(summary.frames == 301 && std::fabs(summary.minimum_fps - 2.0) < 1e-6);
    FIX_CHECK(std::fabs(summary.average_ms - 5300.0 / 301.0) < 1e-5 && summary.maximum_ms == 500.0);
    for (int i = 0; i < 10000; ++i) diag.RecordOverlayCallback("audit", "layer", i < 7000 ? 100 : 1, 1000);
    std::vector<cmm::OverlayLayerTiming> layers;
    diag.SnapshotOverlay(&layers);
    FIX_CHECK(layers.size() == 1 && layers[0].callbacks == 10000);
    FIX_CHECK(layers[0].min_ms == 1.0 && layers[0].max_ms == 100.0 && layers[0].percentile_samples == 2048);
    FIX_CHECK(layers[0].median_ms == 100.0 && layers[0].p95_ms == 100.0);
    auto& config = cmm::HostConfigStore::Instance();
    config.UpdateDiagnosticsEnabled(true);
    config.UpdateDiagnosticsPeriodSeconds(120);
    config.ResetDefaults();
    FIX_CHECK(config.GetSnapshot().diagnostics_enabled && diag.Enabled() && diag.PeriodSeconds() == 60);
    // 默认值恢复后诊断仍在采样，显式关闭才让热路径停下并清空窗口
    // Diagnostics keep sampling after the defaults return; only an explicit disable stops the hot path and clears the window
    config.UpdateDiagnosticsEnabled(false);
    diag.Tick(302, 0.016f);
    diag.SnapshotFrame(&summary);
    FIX_CHECK(summary.frames == 0);
    config.UpdateDiagnosticsEnabled(true);
    return 0;
}

int CheckDisabledKnowledge() {
    auto& registry = cmm::ModRegistry::Instance();
    CrimsonModRegistration registration{};
    registration.struct_size = sizeof(registration);
    registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    registration.mod_id = "audit_disabled";
    registration.fallback_name = "Audit";
    FIX_CHECK(registry.RegisterMod(&registration));
    FIX_CHECK(registry.SetModEnabled(registration.mod_id, false));
    CrimsonKnowledgePopup popup{};
    popup.struct_size = sizeof(popup);
    popup.title = "Title";
    popup.message = "Message";
    FIX_CHECK(!registry.ShowKnowledgePopup(registration.mod_id, popup));
    FIX_CHECK(registry.SetModEnabled(registration.mod_id, true));
    const auto handle = registry.ShowKnowledgePopup(registration.mod_id, popup);
    FIX_CHECK(handle);
    registry.UnregisterMod(registration.mod_id);
    return 0;
}

// 结束匿名命名空间。
// End the anonymous namespace.
}

int TestAuditFixes() {
    if (CheckRetiredHook() || CheckAsyncLog() || CheckLargeAppend() || CheckFrameSnapshots() ||
        CheckDiagnosticsWindow() || CheckDisabledKnowledge()) return 1;
    std::printf("[PASS] TestAuditFixes\n");
    return 0;
}
