#include "overlay/cmm_alt_f4_quit.h"
#include "overlay/cmm_overlay_input.h"

#include <algorithm>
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

namespace {

// 记录游戏窗口过程收到的按键，用于确认退出序列只在菜单关闭后交给游戏。
// Record the keys the game window procedure receives, proving the quit sequence only reaches the game while the menu is closed.
int g_gameKeyDowns = 0;

LRESULT CALLBACK AltF4GameProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_SYSKEYDOWN && wParam == VK_F4) ++g_gameKeyDowns;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

HWND MakeTestWindow() {
    static const ATOM atom = [] {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = AltF4GameProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = L"CmmAltF4QuitTestWindow";
        return RegisterClassW(&windowClass);
    }();
    if (!atom) return nullptr;
    return CreateWindowExW(0, L"CmmAltF4QuitTestWindow", L"CMM Alt+F4 test", 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
}

} // namespace

int TestAltF4MenuInterception() {
    using namespace cmm;
    // bit 29 是 Alt 上下文位，真实的 Alt+F4 系统键消息必带此位。
    // Bit 29 is the Alt context bit carried by every real Alt-F4 system key message.
    constexpr auto altContext = static_cast<LPARAM>(std::uintptr_t{1} << 29);
    auto& input = OverlayInput::Instance();
    const HWND hwnd = MakeTestWindow();
    ALT_F4_EXPECT(hwnd != nullptr);
    input.AttachToWindow(hwnd);
    ALT_F4_EXPECT(input.GetAttachedWindow() == hwnd);

    // 菜单关闭时不接管：Alt+F4 照常交给游戏自己的退出流程。
    // Nothing is taken over while the menu is closed: Alt+F4 reaches the game's own quit flow as usual.
    input.SetMenuOpen(false);
    input.ConsumePendingActions();
    g_gameKeyDowns = 0;
    SendMessageW(hwnd, WM_SYSKEYDOWN, VK_F4, 1 | altContext);
    ALT_F4_EXPECT(g_gameKeyDowns == 1);
    ALT_F4_EXPECT(input.ConsumePendingActions().empty());

    // 菜单打开时吞掉按下与抬起，只压入一次退出请求。
    // While the menu is open the press and the release are swallowed and exactly one quit request is queued.
    input.SetMenuOpen(true);
    ALT_F4_EXPECT(!input.MatchesToggleKey(VK_F4));
    g_gameKeyDowns = 0;
    ALT_F4_EXPECT(SendMessageW(hwnd, WM_SYSKEYDOWN, VK_F4, 1 | altContext) == 0);
    // 系统自动重复只保持吞掉状态，不重复关闭菜单。
    // Auto-repeat stays swallowed without queueing the request again.
    ALT_F4_EXPECT(SendMessageW(hwnd, WM_SYSKEYDOWN, VK_F4, 1 | altContext | (1LL << 30)) == 0);
    ALT_F4_EXPECT(SendMessageW(hwnd, WM_SYSKEYUP, VK_F4, 1 | altContext) == 0);
    ALT_F4_EXPECT(g_gameKeyDowns == 0);
    auto actions = input.ConsumePendingActions();
    ALT_F4_EXPECT(std::find(actions.begin(), actions.end(), OverlayAction::QuitGame) != actions.end());

    // 没有 Alt 上下文的普通 F4 依旧只是菜单内部按键，不产生退出请求。
    // A plain F4 without the Alt context stays an ordinary menu key and never asks to quit.
    ALT_F4_EXPECT(SendMessageW(hwnd, WM_SYSKEYDOWN, VK_F4, 1) == 0);
    actions = input.ConsumePendingActions();
    ALT_F4_EXPECT(std::find(actions.begin(), actions.end(), OverlayAction::QuitGame) == actions.end());

    // 收尾：关闭菜单、摘除子类，并让待补发请求在没有前台窗口时自然过期。
    // Clean up: close the menu, detach the subclass, and let the pending request expire without a foreground window.
    input.SetMenuOpen(false);
    input.DetachFromWindow();
    input.UpdateFrame();
    DestroyWindow(hwnd);

    std::printf("[PASS] TestAltF4MenuInterception\n");
    return 0;
}
