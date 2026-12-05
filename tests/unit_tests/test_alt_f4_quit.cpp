#include "overlay/cmm_alt_f4_quit.h"

#include <cstdint>
#include <cstdio>

#define ALT_F4_EXPECT(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "Alt+F4 quit request failed: %s (%d)\n", #condition, __LINE__); return 1; \
} } while (0)

int TestAltF4QuitInterception() {
    using cmm::AltF4QuitGuard;
    // bit 29 是 Alt 上下文位，真实的 Alt+F4 系统键消息必带此位。
    // Bit 29 is the Alt context bit carried by every real Alt+F4 system key message.
    constexpr auto altContext = static_cast<LPARAM>(std::uintptr_t{1} << 29);
    constexpr LPARAM repeat = static_cast<LPARAM>(std::uintptr_t{1} << 30);

    // 只有带 Alt 上下文的系统键属于退出序列，普通 F4 与其它键都不算。
    // Only system keys carrying the Alt context belong to the quit sequence; plain F4 and other keys do not.
    ALT_F4_EXPECT(AltF4QuitGuard::IsAltF4Sequence(WM_SYSKEYDOWN, VK_F4, altContext));
    ALT_F4_EXPECT(AltF4QuitGuard::IsAltF4Sequence(WM_SYSKEYUP, VK_F4, altContext | repeat));
    ALT_F4_EXPECT(!AltF4QuitGuard::IsAltF4Sequence(WM_KEYDOWN, VK_F4, altContext));
    ALT_F4_EXPECT(!AltF4QuitGuard::IsAltF4Sequence(WM_SYSKEYDOWN, VK_F4, 0));
    ALT_F4_EXPECT(!AltF4QuitGuard::IsAltF4Sequence(WM_SYSKEYDOWN, VK_ESCAPE, altContext));
    ALT_F4_EXPECT(!AltF4QuitGuard::IsAltF4Sequence(WM_MOUSEMOVE, VK_F4, altContext));

    AltF4QuitGuard guard;
    // 未拦截时没有待补发请求。
    // Nothing is pending before an interception.
    ALT_F4_EXPECT(!guard.Pending());
    ALT_F4_EXPECT(!guard.Take(1000));

    // 拦截后菜单关闭前一直待补发，取走后只补发一次。
    // After interception the request stays pending until the menu closes and is replayed exactly once.
    guard.Intercept(1000);
    ALT_F4_EXPECT(guard.Pending());
    ALT_F4_EXPECT(guard.Take(1500));
    ALT_F4_EXPECT(!guard.Pending());
    ALT_F4_EXPECT(!guard.Take(1500));

    // 重复按下只刷新有效期，不会产生第二次补发。
    // A repeat press only refreshes the lifetime window instead of queueing a second replay.
    guard.Intercept(2000);
    guard.Intercept(3000);
    ALT_F4_EXPECT(guard.Take(3000 + AltF4QuitGuard::kRequestLifetimeMs));
    ALT_F4_EXPECT(!guard.Take(3000 + AltF4QuitGuard::kRequestLifetimeMs + 1));

    // 菜单关闭得太晚时请求过期，玩家继续游戏后不会再被退出序列打断。
    // A request that expires because the menu closed too late never interrupts the player later on.
    guard.Intercept(4000);
    ALT_F4_EXPECT(!guard.Take(4000 + AltF4QuitGuard::kRequestLifetimeMs + 1));
    ALT_F4_EXPECT(!guard.Pending());

    // 显式取消直接丢弃待补发请求。
    // An explicit cancellation drops the pending request.
    guard.Intercept(5000);
    guard.Reset();
    ALT_F4_EXPECT(!guard.Pending());
    ALT_F4_EXPECT(!guard.Take(5000));

    std::printf("[PASS] TestAltF4QuitInterception\n");
    return 0;
}
