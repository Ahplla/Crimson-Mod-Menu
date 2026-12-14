#pragma once

#include "../core/cmm_log.h"
#include "../core/cmm_config.h"
#include <Windows.h>
#include <atomic>
#include <array>
#include <cstdio>
#include <mutex>

namespace cmm::trace {

using Tick = unsigned long long;
// No file, stdout or blocking logger calls from input callbacks and Present.
struct RecordLine { Tick tick; char text[192]; };
inline std::array<RecordLine, 128> queue{};
inline size_t count{};
inline std::mutex mutex;
inline std::atomic<unsigned> lost{}, repeats{}, duplicates{};
template<class... Args>
void Record(const char* format, Args... args) noexcept {
    if (!IsHostLoggingEnabled()) return;
    std::unique_lock lock(mutex, std::try_to_lock);
    if (!lock || count == queue.size()) { ++lost; return; }
    auto& line = queue[count++];
    line.tick = GetTickCount64();
    std::snprintf(line.text, sizeof(line.text), format, args...);
}
inline void Flush() {
    std::array<RecordLine, 128> batch;
    size_t size;
    {
        std::lock_guard lock(mutex);
        size = count;
        for (size_t i = 0; i < size; ++i) batch[i] = queue[i];
        count = 0;
    }
    if (!IsHostLoggingEnabled()) return;
    for (size_t i = 0; i < size; ++i)
        LogInfo("%s tick_ms=%llu", batch[i].text, batch[i].tick);
    if (const auto dropped = lost.exchange(0)) LogWarn("OverlayTrace: dropped=%u", dropped);
}

struct Attempt {
    Tick id = 0, start = 0;
};
using Batch = std::array<Attempt, 32>;
inline std::atomic<Tick> sequence{}, present{}, present1{}, tests{}, recursive{}, resizing{},
    wrongChain{}, native{}, prepares{}, prepared{}, polls{}, lastPrepare{}, lastPoll{},
    lastPresent{}, exceptions{}, compositionTicks{}, attaches{}, probeSamples{}, lastKeyRead{}, lastPadRead{};
inline std::atomic<HWND> presented{}, preparing{};
inline std::atomic<const char*> attachState{"not_attempted"};
inline std::atomic<Tick> pending{}, openedAt{}, drawn{}, failed{}, postFg{};
inline std::atomic<bool> firstTimeout{};

inline Attempt Begin(const char* source) {
    Attempt a{++sequence, GetTickCount64()};
    Record("ToggleInput: id=%llu source=%s", a.id, source);
    return a;
}
inline void Result(Attempt a, const char* result) {
    if (a.id) Record("ToggleAction: id=%llu result=%s age_ms=%llu", a.id, result,
                      GetTickCount64() - a.start);
}
inline const char* Blocker(bool valid, bool visible, bool minimized, bool drawable, bool attached) {
    if (!valid) return "invalid_window";
    if (!visible) return "hidden";
    if (minimized) return "minimized";
    if (!drawable) return "swap_chain_unavailable";
    if (!attached) return "window_not_attached";
    return nullptr;
}
inline void Opened(Attempt a) {
    if (!a.id) a = Begin("programmatic");
    openedAt = a.start;
    failed = drawn = postFg = 0;
    firstTimeout = false;
    pending = a.id;
    Result(a, "opened");
}
inline void Finish(Tick id, const char* result) {
    if (!id || !pending.compare_exchange_strong(id, 0)) return;
    Record("MenuFirstFrame: id=%llu result=%s elapsed_ms=%llu", id, result,
            GetTickCount64() - openedAt.load());
}
inline void Failed(const char* stage, HRESULT hr = S_OK) {
    const auto id = pending.load();
    if (!id || failed.exchange(id) == id) return;
    if (FAILED(hr)) Record("MenuFirstFrame: id=%llu first_failure=%s hr=0x%08lx", id, stage, hr);
    else Record("MenuFirstFrame: id=%llu first_failure=%s", id, stage);
}
inline void Drawn(Tick id) {
    if (id && id == pending && drawn.exchange(id) != id)
        Record("MenuFirstFrame: id=%llu result=drawn", id);
}
inline bool Submitted(Tick id, bool success, const char* backend) {
    if (!id || id != pending) return false;
    if (!success) Failed(backend);
    else if (id == drawn) {
        Finish(id, backend);
        return true;
    }
    return false;
}
inline void Exception(const char* stage) noexcept {
    if (++exceptions == 1) {
        Record("OverlayException: stage=%s id=%llu", stage, pending.load());
    }
}

struct Watch {
    Tick since = 0;
    bool warned = false;
    // Require continuous eligibility. A late attach must clear the warning.
    int Update(Tick now, bool stalled) {
        if (!stalled) {
            since = 0;
            const bool recovered = warned;
            warned = false;
            return recovered ? -1 : 0;
        }
        if (!since) since = now;
        if (!warned && now - since >= 15000) { warned = true; return 1; }
        return 0;
    }
};
inline Tick Age(Tick now, Tick then) { return then && now >= then ? now - then : 0; }

// Allow one bounded observation window per continuous input timeout.
struct ProbeWindow {
    ProbeMode mode;
    Tick until{};
    bool triggered{};
    ProbeWindow(ProbeMode policy, Tick now) : mode(policy), until(policy == ProbeMode::Startup ? now + 180000 : 0) {}
    bool Update(Tick now, bool timedOut, bool menuOpen, bool logging) {
        if (mode == ProbeMode::Auto) {
            if (!timedOut) {
                triggered = false;
                until = 0;
            } else if (!triggered && logging) {
                triggered = true;
                until = now + 180000;
            }
            if (menuOpen) until = 0;
        }
        return logging && now < until;
    }
};

struct Monitor {
    Watch watch;
    HWND capture{}, attached{}, display{}, prep{};
    bool active{}, focus{}, eligible{}, dirty{};
    Tick next{}, minNext{};
    void Update(bool composition, bool playing, HWND window, HWND bound) {
        Flush();
        const Tick now = GetTickCount64();
        const bool fg = window && GetForegroundWindow() == window;
        const bool usable = window && IsWindow(window) && IsWindowVisible(window) && !IsIconic(window);
        const auto shown = presented.load(), target = preparing.load();
        const bool changed = window != capture || bound != attached || playing != active ||
            fg != focus || usable != eligible || shown != display || target != prep;
        if (capture != window && !watch.warned) watch = {};
        capture = window; attached = bound; active = playing; focus = fg;
        eligible = usable; display = shown; prep = target;
        const auto poll = lastPoll.load();
        const bool stalled = playing && (!window || !IsWindow(window) ||
            (usable && (bound != window || !poll || Age(now, poll) > 2000)));
        const int transition = watch.Update(now, stalled);
        if (transition > 0) LogWarn("OverlayHealth: input_timeout=1 wait_ms=%llu", now - watch.since);
        if (transition < 0 && playing && usable && window == bound)
            LogInfo("OverlayHealth: input_recovered=1");
        const auto id = pending.load();
        if (id && Age(now, openedAt.load()) >= 5000 && !firstTimeout.exchange(true))
            LogWarn("MenuFirstFrame: id=%llu timeout=1 drawn=%d", id, int(id == drawn));
        dirty |= changed;
        if (!IsHostLoggingEnabled()) return;
        if (!transition && now < next && (!dirty || now < minNext)) return;
        dirty = false;
        minNext = now + 1000;
        next = now + 60000;
        LogInfo("OverlayHealth: backend=%s playing=%d capture=%p present_window=%p prepare_window=%p "
                "attached=%p foreground=%d visible=%d minimized=%d attach_attempts=%llu attach=%s "
                "present=%llu present1=%llu tests=%llu recursive=%llu resizing=%llu wrong_chain=%llu "
                "native=%llu composition_ticks=%llu prepare=%llu prepared=%llu polls=%llu "
                "present_age_ms=%llu prepare_age_ms=%llu poll_age_ms=%llu exceptions=%llu probe_samples=%llu repeats=%u duplicates=%u "
                "last_key_read_ms=%llu last_pad_read_ms=%llu",
                composition ? "DirectComposition" : "Present", int(playing), window, shown, target, bound,
                int(fg), int(IsWindowVisible(window)), int(IsIconic(window)), attaches.load(), attachState.load(),
                present.load(), present1.load(), tests.load(), recursive.load(), resizing.load(),
                wrongChain.load(), native.load(), compositionTicks.load(), prepares.load(), prepared.load(),
                polls.load(), Age(now,lastPresent), Age(now,lastPrepare), Age(now,poll), exceptions.load(),
                probeSamples.load(), repeats.load(), duplicates.load(),
                lastKeyRead.load(std::memory_order_relaxed), lastPadRead.load(std::memory_order_relaxed));
    }
};
} // namespace cmm::trace
