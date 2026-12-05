#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>

namespace cmm {

// Alt+F4 退出请求：菜单打开时先吞掉退出序列，菜单彻底关闭后再把同一次序列交还游戏，由游戏弹出自己的标准退出确认。
// Alt+F4 quit request: swallow the quit sequence while the menu is open, then hand the same sequence back once the menu has
// fully closed so the game raises its own standard quit confirmation.
class AltF4QuitGuard {
public:
    // 请求有效期：菜单关闭得太晚时丢弃，避免玩家继续游戏后退出序列突然生效。
    // Request lifetime: dropped when the menu closes too late, so the quit cannot fire long after the player resumed.
    static constexpr std::uint64_t kRequestLifetimeMs = 10000;

    // 是否为 Alt+F4 的系统按键消息：只有带 Alt 上下文的系统键才属于退出序列。
    // Whether this is an Alt+F4 system-key message: only a system key carrying the Alt context belongs to the quit sequence.
    static bool IsAltF4Sequence(UINT msg, WPARAM key, LPARAM flags) {
        return (msg == WM_SYSKEYDOWN || msg == WM_SYSKEYUP) && key == VK_F4 &&
            (static_cast<std::uintptr_t>(flags) & (std::uintptr_t{1} << 29)) != 0;
    }

    // 记录一次拦截，并刷新有效期起点；菜单关闭前一直保持待补发。
    // Record one interception and refresh the lifetime window; the request stays pending until the menu closes.
    void Intercept(std::uint64_t now) {
        m_interceptedTick.store(now, std::memory_order_release);
        m_pending.store(true, std::memory_order_release);
    }

    bool Pending() const { return m_pending.load(std::memory_order_acquire); }

    // 取走待补发请求，只成功一次；过期请求直接丢弃。
    // Take the pending request once; an expired request is dropped instead.
    bool Take(std::uint64_t now) {
        if (!m_pending.exchange(false, std::memory_order_acq_rel)) return false;
        return now - m_interceptedTick.load(std::memory_order_acquire) <= kRequestLifetimeMs;
    }

    void Reset() { m_pending.store(false, std::memory_order_release); }

private:
    std::atomic<bool> m_pending{false};
    std::atomic<std::uint64_t> m_interceptedTick{0};
};

} // namespace cmm
