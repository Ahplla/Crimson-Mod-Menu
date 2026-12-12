#include "cmm_callback_watchdog.h"
#include "cmm_log.h"
#include "cmm_thread_dump.h"

#include <atomic>
#include <mutex>
#include <unordered_map>

namespace cmm {

struct CallbackWatchState {
    const std::string* modId = nullptr;
    // 累计超时次数，首次超时同样计入；达到上限才停用该模组。
    // Accumulated timeout count including the first timeout; the mod is disabled only once the limit is reached.
    std::uint32_t timeouts = 0;
    // 单次调用持续不返回时的补发转储次数，用于测试与诊断。
    // Count of stall dumps re-emitted while a single call stays running, used by tests and diagnostics.
    std::uint32_t stalls = 0;
    bool disabled = false;
};

namespace {
std::mutex g_watchMutex;
std::atomic<std::uint32_t> g_timeoutMs{kDefaultCallbackTimeoutMs};
// 达到累计超时上限后停用状态保持到宿主卸载，重新注册或关闭超时选项都不能重启该模组。
// Once the accumulated timeout limit is reached the quarantine lasts until host unload; registration and disabling timeouts cannot restart the mod.
std::unordered_map<std::string, CallbackWatchState> g_states;
CallbackWatchScope* g_active = nullptr;
PTP_TIMER g_timer = nullptr;
thread_local CallbackWatchScope* g_threadScope = nullptr;

// 不把系统睡眠和休眠时间计入回调耗时。
// Exclude system sleep and hibernation from callback duration.
ULONGLONG CallbackTimeMs() {
    ULONGLONG ticks = 0;
    QueryUnbiasedInterruptTime(&ticks);
    return ticks / 10000;
}
#ifdef CMM_UNIT_TESTS
std::atomic<ULONGLONG (*)()> g_clock{&CallbackTimeMs};
ULONGLONG Now() { return g_clock.load()(); }
#else
ULONGLONG Now() { return CallbackTimeMs(); }
#endif

struct TimeoutReport {
    const std::string* modId = nullptr;
    const char* name = nullptr;
    std::uintptr_t address = 0;
    DWORD threadId = 0;
    ULONGLONG elapsed = 0;
    std::uint32_t limit = 0;
    std::uint32_t timeouts = 0;
    bool quarantined = false;
    // 同一次调用持续越过下一个阈值时只补发转储，不改变隔离状态。
    // Set when one call passes the next threshold: only a dump is re-emitted and the quarantine state stays unchanged.
    bool stalled = false;
};

void ReportTimeout(const TimeoutReport& report) {
    if (!report.modId) return;
    // 未达上限时说明已用次数，达到上限后才报告停用。
    // Report how many timeouts are used until the limit, and the quarantine once it is reached.
    if (report.quarantined) {
        LogError("Mod callback timeout: mod=%s callback=%s address=%p thread=%lu elapsed=%llu ms limit=%u ms; "
                 "timeout limit reached at %u timed-out call(s); future callbacks disabled until restart; "
                 "active callback is not interrupted and may still block its thread",
                 report.modId->c_str(), report.name ? report.name : "unknown", reinterpret_cast<void*>(report.address),
                 report.threadId, report.elapsed, report.limit, report.timeouts);
        return;
    }
    if (report.stalled) {
        LogError("Mod callback still running past its timeout: mod=%s callback=%s address=%p thread=%lu elapsed=%llu ms limit=%u ms; "
                 "thread stack dump covers the callback thread while polling is active; "
                 "the call is not interrupted and may still block its thread",
                 report.modId->c_str(), report.name ? report.name : "unknown", reinterpret_cast<void*>(report.address),
                 report.threadId, report.elapsed, report.limit);
        return;
    }
    LogError("Mod callback timeout: mod=%s callback=%s address=%p thread=%lu elapsed=%llu ms limit=%u ms; "
             "callbacks continue (timed out %u of %u allowed); active callback is not interrupted and may still block its thread",
             report.modId->c_str(), report.name ? report.name : "unknown", reinterpret_cast<void*>(report.address),
             report.threadId, report.elapsed, report.limit, report.timeouts, kCallbackTimeoutQuarantineLimit);
}
}

struct CallbackWatchAccess {
    // 记录只在短临界区内访问；模组执行、日志和注册表锁均在临界区之外。
    // Access records only in short critical sections; mod execution, logging and registry locks stay outside them.
    static TimeoutReport Expire(CallbackWatchScope& scope, ULONGLONG now) {
        const auto elapsed = scope.m_elapsed + (scope.m_paused || now < scope.m_started ? 0 : now - scope.m_started);
        if (!scope.m_limit || scope.m_state->disabled || elapsed < scope.m_limit) return {};
        if (!scope.m_timedOut) {
            // 同一次调用只在首次越限时计一次，避免轮询重复计数。
            // Count a single timeout per call at its first overrun so polling cannot double count it.
            scope.m_timedOut = true;
            scope.m_stalledSteps = 1;
            const auto timeouts = ++scope.m_state->timeouts;
            const bool quarantined = timeouts >= kCallbackTimeoutQuarantineLimit;
            if (quarantined) scope.m_state->disabled = true;
            return {scope.m_state->modId, scope.m_name, scope.m_address,
                    scope.m_threadId, elapsed, scope.m_limit, timeouts, quarantined, false};
        }
        // 单次调用持续不返回时按阈值的整数倍补发转储，让卡死现场和 1.4.0 一样可诊断，但仍不隔离该模组。
        // A single call that stays running re-emits a dump per further multiple of the limit, keeping a hung callback as diagnosable as it was in 1.4.0 without quarantining the mod.
        if (scope.m_stallDumps >= kCallbackTimeoutStallDumpLimit) return {};
        const auto steps = static_cast<std::uint32_t>(elapsed / scope.m_limit);
        if (steps <= scope.m_stalledSteps) return {};
        scope.m_stalledSteps = steps;
        ++scope.m_stallDumps;
        ++scope.m_state->stalls;
        return {scope.m_state->modId, scope.m_name, scope.m_address,
                scope.m_threadId, elapsed, scope.m_limit, scope.m_state->timeouts, false, true};
    }

    static void CALLBACK Poll(PTP_CALLBACK_INSTANCE, void*, PTP_TIMER) {
        for (;;) {
            TimeoutReport report;
            {
                std::lock_guard lock(g_watchMutex);
                const auto now = Now();
                for (auto* scope = g_active; scope; scope = scope->m_next) {
                    report = Expire(*scope, now);
                    if (report.modId) break;
                }
            }
            if (!report.modId) return;
            // 线程栈转储只在最终停用或单次调用持续卡死时生成，其余超时仅记录耗时，避免重复转储淹没日志。
            // Dump the thread stack only on the final quarantine or while one call stays running; other timeouts just record the elapsed time.
            if (report.quarantined || report.stalled) thread_dump::OnCallbackTimeout(report.threadId);
            ReportTimeout(report);
        }
    }
};

#ifdef CMM_UNIT_TESTS
void SetCallbackClockForTests(ULONGLONG (*clock)()) { g_clock.store(clock ? clock : &CallbackTimeMs); }
void PollCallbackWatchdogForTests() { CallbackWatchAccess::Poll(nullptr, nullptr, nullptr); }
std::uint32_t GetModCallbackTimeoutsForTests(const std::string& modId) {
    std::lock_guard lock(g_watchMutex);
    const auto found = g_states.find(modId);
    return found == g_states.end() ? 0 : found->second.timeouts;
}
std::uint32_t GetModCallbackStallsForTests(const std::string& modId) {
    std::lock_guard lock(g_watchMutex);
    const auto found = g_states.find(modId);
    return found == g_states.end() ? 0 : found->second.stalls;
}
#endif

bool StartCallbackWatchdog() {
    std::lock_guard lock(g_watchMutex);
    if (g_timer) return true;
    g_timer = CreateThreadpoolTimer(&CallbackWatchAccess::Poll, nullptr, nullptr);
    if (!g_timer) return false;
    // 每 50 毫秒检查一次，包括始终不返回的调用；正常返回时还会立即检查耗时。
    // Check every 50 milliseconds, including calls that never return; normal returns also check elapsed time immediately.
    LARGE_INTEGER relative{};
    relative.QuadPart = -500000;
    FILETIME due{relative.LowPart, static_cast<DWORD>(relative.HighPart)};
    SetThreadpoolTimer(g_timer, &due, 50, 0);
    return true;
}

void StopCallbackWatchdog() {
    PTP_TIMER timer;
    {
        std::lock_guard lock(g_watchMutex);
        timer = std::exchange(g_timer, nullptr);
    }
    if (!timer) return;
    SetThreadpoolTimer(timer, nullptr, 0, 0);
    WaitForThreadpoolTimerCallbacks(timer, TRUE);
    CloseThreadpoolTimer(timer);
}

void SetCallbackTimeoutMs(std::uint32_t timeoutMs) {
    if (timeoutMs && (timeoutMs < kMinCallbackTimeoutMs || timeoutMs > kMaxCallbackTimeoutMs)) {
        timeoutMs = kDefaultCallbackTimeoutMs;
    }
    g_timeoutMs.store(timeoutMs, std::memory_order_relaxed);
}

std::uint32_t GetCallbackTimeoutMs() {
    return g_timeoutMs.load(std::memory_order_relaxed);
}

bool AreModCallbacksDisabled(const std::string& modId) {
    std::lock_guard lock(g_watchMutex);
    const auto found = g_states.find(modId);
    return found != g_states.end() && found->second.disabled;
}

CallbackWatchScope::CallbackWatchScope(const std::string& modId, const char* callbackName, std::uintptr_t address)
    : m_name(callbackName), m_address(address), m_threadId(GetCurrentThreadId()), m_limit(GetCallbackTimeoutMs()) {
    std::lock_guard lock(g_watchMutex);
    auto [entry, inserted] = g_states.try_emplace(modId);
    m_state = &entry->second;
    if (inserted) m_state->modId = &entry->first;
    m_allowed = !m_state->disabled;
    if (!m_allowed) return;
    // 宿主自身不永久隔离；子模组回调仍有独立的计时和停用状态。
    // Never quarantine the host itself; child mod callbacks retain independent timing and quarantine.
    if (modId == "CrimsonModMenu") m_limit = 0;
    m_started = Now();
    m_parent = g_threadScope;
    if (m_parent) {
        if (m_started >= m_parent->m_started) m_parent->m_elapsed += m_started - m_parent->m_started;
        m_parent->m_paused = true;
    }
    g_threadScope = this;
    m_next = g_active;
    if (m_next) m_next->m_previous = this;
    g_active = this;
    m_linked = true;
}

CallbackWatchScope::~CallbackWatchScope() {
    if (m_linked) Finish();
}

bool CallbackWatchScope::Finish() {
    TimeoutReport report;
    {
        std::lock_guard lock(g_watchMutex);
        if (!m_linked) return m_allowed = m_allowed && !m_state->disabled && !m_timedOut;
        const auto now = Now();
        report = CallbackWatchAccess::Expire(*this, now);
        if (!m_paused && now >= m_started) m_elapsed += now - m_started;
        // 子模组的耗时不归咎于父模组，同模组的嵌套调用仍累计耗时。
        // Do not charge a child mod's duration to its parent; nested calls within one mod still accumulate.
        if (m_parent) {
            if (m_parent->m_state == m_state) m_parent->m_elapsed += m_elapsed;
            m_parent->m_started = now;
            m_parent->m_paused = false;
        }
        g_threadScope = m_parent;
        // 本次超时调用的结果仍按失败处理；后续调用在未达累计上限前继续。
        // The timed-out call still reports failure; later calls continue until the accumulated limit is reached.
        m_allowed = !m_state->disabled && !m_timedOut;
        if (m_previous) m_previous->m_next = m_next;
        else g_active = m_next;
        if (m_next) m_next->m_previous = m_previous;
        m_linked = false;
    }
    ReportTimeout(report);
    return m_allowed;
}

}
