// 验证仍在执行的回调超时、跨回调停用、线程亲和性与配置持久化。
// Verify timeouts during active calls, quarantine across callbacks, thread affinity and config persistence.
#include "core/cmm_callback_watchdog.h"
#include "core/cmm_config.h"
#include "mod_discovery/cmm_registry.h"
#include "crimson_mod_menu.hpp"

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <thread>

#define WATCH_EXPECT(condition) do { if (!(condition)) { \
    std::printf("[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #condition); return 1; } } while (0)

namespace {
ULONGLONG simulatedAwakeMs = 0;
ULONGLONG SimulatedAwakeClock() { return simulatedAwakeMs; }

int TestAwakeAndNestedTiming() {
    struct RestoreClock {
        ~RestoreClock() { cmm::SetCallbackClockForTests(nullptr); }
    } restore;
    cmm::SetCallbackClockForTests(&SimulatedAwakeClock);
    simulatedAwakeMs = 1000;
    {
        cmm::CallbackWatchScope scope("watch_suspend", nullptr, 0);
        simulatedAwakeMs += 40;
        // 睡眠期间无偏时钟不前进，反复轮询也不得隔离。
        // The unbiased clock does not advance during suspend; repeated polls must not quarantine.
        for (int i = 0; i < 10; ++i) cmm::PollCallbackWatchdogForTests();
        WATCH_EXPECT(scope.Finish() && !cmm::AreModCallbacksDisabled("watch_suspend"));
    }
    {
        cmm::CallbackWatchScope parent("watch_innocent_parent", "parent", 0);
        simulatedAwakeMs += 30;
        {
            cmm::CallbackWatchScope child("watch_slow_child", nullptr, 0);
            simulatedAwakeMs += 140;
            cmm::PollCallbackWatchdogForTests();
            WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_innocent_parent"));
            WATCH_EXPECT(!child.Finish());
        }
        simulatedAwakeMs += 30;
        WATCH_EXPECT(parent.Finish());
    }
    {
        cmm::CallbackWatchScope parent("watch_recursive", "parent", 0);
        simulatedAwakeMs += 60;
        {
            cmm::CallbackWatchScope child("watch_recursive", "child", 0);
            simulatedAwakeMs += 60;
            WATCH_EXPECT(child.Finish());
        }
        WATCH_EXPECT(!parent.Finish());
    }
    {
        cmm::CallbackWatchScope host("CrimsonModMenu", "host", 0);
        simulatedAwakeMs += 10000;
        cmm::PollCallbackWatchdogForTests();
        WATCH_EXPECT(host.Finish() && !cmm::AreModCallbacksDisabled("CrimsonModMenu"));
    }
    {
        // 单次调用持续不返回时按阈值整数倍补发转储，但始终不隔离该模组。
        // A call that stays running re-emits a dump per multiple of the limit while the mod is never quarantined.
        cmm::CallbackWatchScope stalled("watch_stalled", "stalled", 0);
        simulatedAwakeMs += 140;
        cmm::PollCallbackWatchdogForTests();
        WATCH_EXPECT(cmm::GetModCallbackTimeoutsForTests("watch_stalled") == 1);
        WATCH_EXPECT(cmm::GetModCallbackStallsForTests("watch_stalled") == 0);
        simulatedAwakeMs += 120;
        cmm::PollCallbackWatchdogForTests();
        WATCH_EXPECT(cmm::GetModCallbackStallsForTests("watch_stalled") == 1);
        WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_stalled"));
        // 超出阈值的调用自身仍按失败处理。
        // The call that ran past its limit still reports failure.
        WATCH_EXPECT(!stalled.Finish());
    }
    return 0;
}

struct WatchdogFixture {
    std::uint32_t previousTimeout = cmm::GetCallbackTimeoutMs();
    WatchdogFixture() { cmm::ModRegistry::Instance().Clear(); cmm::SetCallbackTimeoutMs(100); }
    ~WatchdogFixture() {
        cmm::StopCallbackWatchdog();
        cmm::ModRegistry::Instance().Clear();
        cmm::SetCallbackTimeoutMs(previousTimeout);
    }
};

struct CallState {
    int calls = 0;
    DWORD thread = 0;
    DWORD delay = 0;
};

void Draw(const char*, const CrimsonOverlayRenderContext*, void* user) {
    auto& state = *static_cast<CallState*>(user);
    ++state.calls;
    state.thread = GetCurrentThreadId();
    if (state.delay) Sleep(state.delay);
}

bool Register(const char* id, CrimsonModRegistration reg = {}) {
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = id;
    reg.fallback_name = id;
    return cmm::ModRegistry::Instance().RegisterMod(&reg);
}

bool Overlay(const char* id, CrimsonModOverlayRenderFn render, void* data) {
    CrimsonOverlayLayer layer{};
    layer.fields = CRIMSON_OVERLAY_ALL;
    layer.enabled = 1;
    layer.on_render = render;
    layer.user_data = data;
    return cmm::ModRegistry::Instance().SetOverlayLayer(id, "hud", &layer);
}

struct BlockedCall {
    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
    std::atomic<bool> returned{false};
    std::thread thread;
    ~BlockedCall() { release.store(true); if (thread.joinable()) thread.join(); }
};

template<class Predicate>
bool Await(Predicate predicate) {
    const auto start = GetTickCount64();
    while (!predicate()) {
        if (GetTickCount64() - start >= 3000) return false;
        Sleep(5);
    }
    return true;
}

void Spin(const char*, const CrimsonOverlayRenderContext*, void* user) {
    auto& state = *static_cast<BlockedCall*>(user);
    state.entered.store(true);
    // 测试自身保留五秒逃生期限，避免回归错误永久挂住整套测试。
    // Keep a five-second escape deadline in the test itself so regressions cannot hang the entire suite.
    const auto started = GetTickCount64();
    while (!state.release.load() && GetTickCount64() - started < 5000) YieldProcessor();
    state.returned.store(true);
}

// 首次超时同样计入累计次数，这里把剩余次数用尽，达到上限的那次调用之后模组被停用。
// The first timeout counts toward the limit; these calls use the remainder so the mod is disabled once the limit is reached.
void ExhaustTimeoutRetries(const char* modId) {
    for (std::uint32_t i = 0; i < cmm::kCallbackTimeoutQuarantineLimit; ++i) {
        cmm::CallbackWatchScope scope(modId, "retry_burn", 0);
        if (!scope) return;
        Sleep(140);
        scope.Finish();
    }
}
}

int TestCallbackWatchdog() {
    WatchdogFixture fixture;
    WATCH_EXPECT(TestAwakeAndNestedTiming() == 0);
    // 停用必须落在同一模组累计第 5 次超时上，首次超时同样计入，此前四次仍允许继续回调。
    // Quarantine must land on the fifth accumulated timeout of one mod, the first timeout included, while the earlier four still allow callbacks.
    for (std::uint32_t i = 1; i <= cmm::kCallbackTimeoutQuarantineLimit; ++i) {
        cmm::CallbackWatchScope countScope("watch_count", "count_limit", 0);
        WATCH_EXPECT(static_cast<bool>(countScope));
        Sleep(140);
        // 超时的那次调用本身按失败处理，与是否已达上限无关。
        // The timed-out call itself reports failure whether or not the limit is reached.
        WATCH_EXPECT(!countScope.Finish());
        const bool quarantined = cmm::AreModCallbacksDisabled("watch_count");
        WATCH_EXPECT(cmm::GetModCallbackTimeoutsForTests("watch_count") == i);
        WATCH_EXPECT(quarantined == (i == cmm::kCallbackTimeoutQuarantineLimit));
    }
    // 停用之后不再创建监视记录，等效于该模组不再收到回调。
    // Once quarantined no watch record is created, so the mod receives no further callbacks.
    {
        cmm::CallbackWatchScope afterQuarantine("watch_count", "count_limit", 0);
        WATCH_EXPECT(!afterQuarantine);
    }
    auto& registry = cmm::ModRegistry::Instance();
    CallState healthy;
    WATCH_EXPECT(Register("watch_healthy") && Overlay("watch_healthy", Draw, &healthy));
    registry.RenderOverlayLayers({});
    WATCH_EXPECT(healthy.calls == 1 && healthy.thread == GetCurrentThreadId());
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_healthy"));

    // 无后台计时器时也在返回处检查超时；首次超时只失效本次结果，继续调用直到累计达到超时上限。
    // Even without a background timer, check elapsed time at return; a single timeout only invalidates that call while the accumulated limit is not reached.
    CallState slow{0, 0, 140};
    int saves = 0;
    CrimsonModRegistration reg{};
    reg.user_data = &saves;
    reg.on_save_config = [](const CrimsonModConfigEntry*, std::uint32_t, void* user) { ++*static_cast<int*>(user); };
    WATCH_EXPECT(Register("watch_slow", reg) && Overlay("watch_slow", Draw, &slow));
    registry.RenderOverlayLayers({});
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_slow") && slow.calls == 1);
    ExhaustTimeoutRetries("watch_slow");
    WATCH_EXPECT(cmm::AreModCallbacksDisabled("watch_slow"));
    registry.RenderOverlayLayers({});
    WATCH_EXPECT(slow.calls == 1 && healthy.calls == 3);
    WATCH_EXPECT(!registry.SaveMod(1) && saves == 0);
    WATCH_EXPECT(registry.GetModsSnapshot()[1].has_unsaved_changes);
    WATCH_EXPECT(registry.UnregisterMod("watch_slow") && Register("watch_slow", reg));
    WATCH_EXPECT(!registry.SaveMod(1) && saves == 0);

    // 查询返回超时结果时丢弃数据，避免把迟到响应发布到菜单。
    // Discard a timed-out query result so late responses do not populate the menu.
    reg = {};
    reg.get_mod_info = [](const char*, CrimsonModInfo* info, void*) {
        Sleep(140);
        info->mod_name = "late response";
        return 1;
    };
    WATCH_EXPECT(Register("watch_query", reg));
    registry.EnsureModListInfoLoaded("eng");
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_query"));
    WATCH_EXPECT(registry.GetModsSnapshot()[2].mod_name != "late response");
    ExhaustTimeoutRetries("watch_query");
    WATCH_EXPECT(cmm::AreModCallbacksDisabled("watch_query"));

    // 发生异常后查询必须保持可重试，仅在成功时缓存结果。
    // A fault must leave the query retryable. Cache only the successful result.
    int tabQueries = 0;
    reg = {};
    reg.user_data = &tabQueries;
    reg.get_tabs = [](const char*, CrimsonModTabList*, void* user) -> int {
        if (++*static_cast<int*>(user) == 1) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
        return 1;
    };
    WATCH_EXPECT(Register("watch_exception", reg));
    registry.EnsureModTabsLoaded(3, "eng");
    WATCH_EXPECT(tabQueries == 1 && !registry.GetModsSnapshot()[3].tabs_loaded);
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_exception"));
    registry.EnsureModTabsLoaded(3, "eng");
    WATCH_EXPECT(tabQueries == 2 && registry.GetModsSnapshot()[3].tabs_loaded);

    WATCH_EXPECT(Register("watch_dialog"));
    CrimsonDialogOptions options{};
    options.message = "timeout test";
    options.on_result = [](CrimsonDialogHandle, CrimsonDialogResult, void*) { Sleep(140); };
    const auto dialog = registry.ShowDialog("watch_dialog", options);
    WATCH_EXPECT(dialog && registry.CompleteDialog(dialog, CRIMSON_DIALOG_YES));
    registry.DispatchDialogResults();
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_dialog"));
    ExhaustTimeoutRetries("watch_dialog");
    WATCH_EXPECT(cmm::AreModCallbacksDisabled("watch_dialog"));

    // 关闭监测允许慢调用，但已经停用的模组仍保持停用。
    // Disabling monitoring allows slow calls while previously quarantined mods remain blocked.
    cmm::SetCallbackTimeoutMs(0);
    CallState disabled{0, 0, 140};
    WATCH_EXPECT(Register("watch_off") && Overlay("watch_off", Draw, &disabled));
    registry.RenderOverlayLayers({});
    WATCH_EXPECT(disabled.calls == 1 && !cmm::AreModCallbacksDisabled("watch_off"));
    WATCH_EXPECT(slow.calls == 1 && !registry.SaveMod(1));
    registry.Clear();
    cmm::SetCallbackTimeoutMs(100);

    reg = {};
    reg.on_save_config = [](const CrimsonModConfigEntry*, std::uint32_t, void*) { Sleep(140); };
    WATCH_EXPECT(Register("watch_save", reg));
    WATCH_EXPECT(!registry.SaveMod(0));
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_save") && registry.GetModsSnapshot()[0].has_unsaved_changes);
    ExhaustTimeoutRetries("watch_save");
    WATCH_EXPECT(cmm::AreModCallbacksDisabled("watch_save") && registry.GetModsSnapshot()[0].has_unsaved_changes);

    WATCH_EXPECT(Register("watch_page"));
    int inputs = 0;
    CrimsonModCustomPageCallbacks callbacks{};
    callbacks.on_render = [](const char*, const CrimsonCustomRenderContext*, void*) { Sleep(140); };
    callbacks.on_input = [](const char*, const CrimsonCustomInputEvent*, void* user) {
        ++*static_cast<int*>(user);
        return 1;
    };
    WATCH_EXPECT(registry.OpenCustomPage("watch_page", "page", &callbacks, &inputs));
    registry.RenderCustomPage({});
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_page"));
    ExhaustTimeoutRetries("watch_page");
    WATCH_EXPECT(cmm::AreModCallbacksDisabled("watch_page"));
    WATCH_EXPECT(!registry.DispatchCustomPageInput({}) && inputs == 0);
    WATCH_EXPECT(registry.CloseCustomPage("watch_page"));

    reg = {};
    reg.on_custom_row_input = [](const char*, const char*, const CrimsonCustomInputEvent*, void*) {
        Sleep(140);
        return 1;
    };
    WATCH_EXPECT(Register("watch_row", reg));
    WATCH_EXPECT(!registry.DispatchCustomRowInput("watch_row", "tab", "item", {}));
    WATCH_EXPECT(!cmm::AreModCallbacksDisabled("watch_row"));
    ExhaustTimeoutRetries("watch_row");
    WATCH_EXPECT(cmm::AreModCallbacksDisabled("watch_row"));
    registry.Clear();

    // 忙循环必须在尚未返回时被发现；停止监视器不依赖该循环结束。
    // Detect a busy loop before it returns; stopping monitoring must not depend on that loop finishing.
    WATCH_EXPECT(cmm::StartCallbackWatchdog());
    WATCH_EXPECT(cmm::StartCallbackWatchdog());
    BlockedCall blocked;
    WATCH_EXPECT(Register("watch_blocked") && Overlay("watch_blocked", Spin, &blocked));
    blocked.thread = std::thread([&] { registry.RenderOverlayLayers({}); });
    WATCH_EXPECT(Await([&] { return blocked.entered.load(); }));
    // 首次超时仍允许后续回调，累计达到超时上限（含首次）才停用。
    // The first timeout still allows later calls; the mod is disabled only at the accumulated limit, first timeout included.
    WATCH_EXPECT(Await([&] { return cmm::GetModCallbackTimeoutsForTests("watch_blocked") >= 1; }));
    WATCH_EXPECT(!blocked.returned.load() && !cmm::AreModCallbacksDisabled("watch_blocked"));
    cmm::StopCallbackWatchdog();
    WATCH_EXPECT(!blocked.returned.load());
    blocked.release.store(true);
    blocked.thread.join();
    WATCH_EXPECT(blocked.returned.load());
    ExhaustTimeoutRetries("watch_blocked");
    WATCH_EXPECT(cmm::AreModCallbacksDisabled("watch_blocked"));
    // 停用后不再进入该模组的绘制回调。
    // A quarantined mod no longer receives overlay calls.
    blocked.entered.store(false);
    registry.RenderOverlayLayers({});
    WATCH_EXPECT(!blocked.entered.load());
    WATCH_EXPECT(cmm::StartCallbackWatchdog());
    cmm::StopCallbackWatchdog();

    // 同线程嵌套和跨线程并发各自维护记录，正常调用不会污染其他模组状态。
    // Nested calls and concurrent threads keep distinct records without contaminating healthy mods.
    {
        cmm::CallbackWatchScope outer("watch_nested", "outer", 0);
        cmm::CallbackWatchScope inner("watch_nested", "inner", 0);
        WATCH_EXPECT(outer && inner);
        WATCH_EXPECT(inner.Finish() && outer.Finish());
    }
    std::atomic<int> completed{0};
    auto invoke = [&] {
        for (int i = 0; i < 500; ++i) {
            cmm::CallbackWatchScope scope("watch_parallel", "parallel", 0);
            if (scope && scope.Finish()) ++completed;
        }
    };
    std::thread first(invoke), second(invoke);
    first.join();
    second.join();
    WATCH_EXPECT(completed == 1000 && !cmm::AreModCallbacksDisabled("watch_parallel"));
    std::printf("[PASS] TestCallbackWatchdog\n");
    return 0;
}

int TestCallbackTimeoutConfig() {
    auto& store = cmm::HostConfigStore::Instance();
    const auto oldPath = store.GetPath();
    wchar_t executable[MAX_PATH]{};
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    const auto path = std::filesystem::path(executable).parent_path() / "cmm_timeout_test.ini";
    struct Restore {
        cmm::HostConfigStore& store;
        std::wstring oldPath;
        std::filesystem::path path;
        ~Restore() {
            store.SetPath(oldPath);
            store.ResetDefaults();
            std::error_code error;
            std::filesystem::remove(path, error);
        }
    } restore{store, oldPath, path};
    store.SetPath(path.wstring());
    struct Case { const char* value; std::uint32_t expected; };
    const Case cases[] = {
        {"0", 0}, {"100", 100}, {" 3000 ", 3000}, {"60000", 60000},
        {"99", 2000}, {"60001", 2000}, {"-1", 2000}, {"100junk", 2000},
        {"4294967296", 2000}, {"", 2000}, {"abc", 2000}
    };
    for (const auto& test : cases) {
        { std::ofstream out(path); out << "[Safety]\nCallbackTimeoutMs=" << test.value << '\n'; }
        WATCH_EXPECT(store.Load().callback_timeout_ms == test.expected);
        WATCH_EXPECT(cmm::GetCallbackTimeoutMs() == test.expected);
        WATCH_EXPECT(store.SaveNow());
        WATCH_EXPECT(store.Load().callback_timeout_ms == test.expected);
    }
    { std::ofstream out(path); out << "[General]\nAutoSave=false\n"; }
    WATCH_EXPECT(store.Load().callback_timeout_ms == 2000);
    store.ResetDefaults();
    WATCH_EXPECT(cmm::GetCallbackTimeoutMs() == 2000);
    std::printf("[PASS] TestCallbackTimeoutConfig\n");
    return 0;
}
