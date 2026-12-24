#pragma once

#include <chrono>

namespace cmm {

// 菜单开关热键共用同一防抖间隔，动画仍使用原有时钟。
// Both hotkey directions share one debounce interval, independent of animation ticks.
using MenuToggleClock = std::chrono::steady_clock;
inline constexpr auto kMenuToggleDebounce = std::chrono::milliseconds{200};

constexpr bool MenuToggleReady(MenuToggleClock::time_point last, MenuToggleClock::time_point now) noexcept {
    return last == MenuToggleClock::time_point::min() || now - last >= kMenuToggleDebounce;
}

} // namespace cmm
