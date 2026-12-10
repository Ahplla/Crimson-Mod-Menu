#pragma once

#include <windows.h>
#include <cstdint>
#include <string>
#include <type_traits>
#include <utility>

namespace cmm {

inline constexpr std::uint32_t kDefaultCallbackTimeoutMs = 2000;
inline constexpr std::uint32_t kMinCallbackTimeoutMs = 100;
inline constexpr std::uint32_t kMaxCallbackTimeoutMs = 60000;
// 单个模组的超时重试上限：首次超时后宿主仍继续回调该模组，累计超时超过该次数才停用。
// Per-mod timeout retry limit: after the first timeout the host keeps invoking the mod and stops only once more than this many calls timed out.
inline constexpr std::uint32_t kCallbackTimeoutRetryLimit = 5;

// 启停只由宿主生命周期线程调用；停止监视器不等待模组回调返回。
// Only the host lifecycle thread starts and stops monitoring; stopping never waits for mod callbacks.
bool StartCallbackWatchdog();
void StopCallbackWatchdog();
void SetCallbackTimeoutMs(std::uint32_t timeoutMs);
std::uint32_t GetCallbackTimeoutMs();
// 单次超时不再停用模组；累计超时超过重试上限后该调用返回 true。
// A single timeout no longer disables a mod; this returns true only after timeouts exceed the retry limit.
bool AreModCallbacksDisabled(const std::string& modId);

#ifdef CMM_UNIT_TESTS
void SetCallbackClockForTests(ULONGLONG (*clock)());
void PollCallbackWatchdogForTests();
std::uint32_t GetModCallbackTimeoutsForTests(const std::string& modId);
#endif

struct CallbackWatchState;
struct CallbackWatchAccess;

// 只观测原线程上的调用；超时后继续回调并在达到重试上限后停用，不终止线程或移动借用的渲染资源。
// Observe calls on their original thread; timeouts keep calling the mod and disable it at the retry limit without terminating threads or moving borrowed render resources.
class CallbackWatchScope {
public:
    // 回调名称必须是宿主的静态字符串，监视线程不会读取模组拥有的内存。
    // Callback names must be host static strings so monitoring never reads mod-owned memory.
    CallbackWatchScope(const std::string& modId, const char* callbackName, std::uintptr_t address);
    ~CallbackWatchScope();
    CallbackWatchScope(const CallbackWatchScope&) = delete;
    CallbackWatchScope& operator=(const CallbackWatchScope&) = delete;
    explicit operator bool() const { return m_allowed; }
    bool Finish();

private:
    friend struct CallbackWatchAccess;
    CallbackWatchState* m_state = nullptr;
    CallbackWatchScope* m_previous = nullptr;
    CallbackWatchScope* m_next = nullptr;
    CallbackWatchScope* m_parent = nullptr;
    const char* m_name = nullptr;
    std::uintptr_t m_address = 0;
    ULONGLONG m_started = 0;
    ULONGLONG m_elapsed = 0;
    DWORD m_threadId = 0;
    std::uint32_t m_limit = 0;
    bool m_allowed = false;
    bool m_linked = false;
    bool m_paused = false;
    // 同一次调用只在首次越限时计一次超时，轮询重复扫描不会重复消耗重试次数。
    // A single call counts one timeout at its first overrun so repeated polls cannot consume extra retries.
    bool m_timedOut = false;
};

// SEH 仍由独立叶函数处理，RAII 在其外层保证异常路径也撤销监视记录。
// A separate leaf function handles SEH; outer RAII removes watch records on exception paths too.
template<class Invoke, class Callback, class... Args>
auto InvokeModCallback(const std::string& modId, const char* name,
                       Invoke invoke, Callback callback, Args&&... args) {
    using Result = std::invoke_result_t<Invoke, Callback, Args...>;
    using Return = std::conditional_t<std::is_void_v<Result>, bool, Result>;
    if (!callback) return Return{};
    CallbackWatchScope scope(modId, name, reinterpret_cast<std::uintptr_t>(callback));
    if (!scope) return Return{};
    if constexpr (std::is_void_v<Result>) {
        invoke(callback, std::forward<Args>(args)...);
        return scope.Finish();
    } else {
        const auto result = invoke(callback, std::forward<Args>(args)...);
        return scope.Finish() ? result : Return{};
    }
}

}
