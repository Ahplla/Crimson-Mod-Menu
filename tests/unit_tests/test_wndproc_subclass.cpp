// 文件用途：验证游戏窗口子类化的安装、摘除与被别的子类压住时的转发行为
// File purpose: verify game-window subclass install, removal, and forwarding when another subclass sits on top
#include "overlay/cmm_overlay_input.h"

#include <windows.h>
#include <objbase.h>

#include <atomic>
#include <cstdio>
#include <thread>

#define WNDPROC_EXPECT(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "WndProc subclass test failed: %s (%d)\n", #condition, __LINE__); return 1; \
} } while (0)

namespace {

constexpr UINT kProbe = WM_USER + 0x77;
int g_gameProbes = 0;
int g_gameKeys = 0;
int g_gamePrivateMessages = 0;
WNDPROC g_foreignNext = nullptr;
int g_foreignCalls = 0;

// 模拟游戏自身的窗口过程
// Stands in for the game's own window procedure
LRESULT CALLBACK GameProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == kProbe) { ++g_gameProbes; return 0x5A; }
    if (msg == WM_KEYDOWN) ++g_gameKeys;
    if (msg >= WM_APP + 0x430 && msg <= WM_APP + 0x43F) ++g_gamePrivateMessages;
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// 模拟后装的第三方子类（ReShade / 其他模组）
// Stands in for a later third-party subclass (ReShade / another mod)
LRESULT CALLBACK ForeignProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ++g_foreignCalls;
    return CallWindowProcW(g_foreignNext, hwnd, msg, wParam, lParam);
}

void Pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
}

HWND MakeWindow() {
    static const ATOM atom = [] {
        WNDCLASSW windowClass{};
        windowClass.lpfnWndProc = GameProc;
        windowClass.hInstance = GetModuleHandleW(nullptr);
        windowClass.lpszClassName = L"CmmSubclassTestWindow";
        return RegisterClassW(&windowClass);
    }();
    if (!atom) return nullptr;
    return CreateWindowExW(0, L"CmmSubclassTestWindow", L"CMM subclass test", 0, 0, 0, 1, 1,
                           HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
}

LONG_PTR ProcOf(HWND hwnd) { return GetWindowLongPtrW(hwnd, GWLP_WNDPROC); }

} // namespace

int TestWndProcSubclassChain() {
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    auto& input = cmm::OverlayInput::Instance();
    const auto game = reinterpret_cast<LONG_PTR>(&GameProc);
    HWND a = MakeWindow();
    HWND b = MakeWindow();
    WNDPROC_EXPECT(a && b);

    // 无人压在上面时，摘除会恢复游戏窗口过程
    // With nobody on top, detaching restores the game's window procedure
    input.AttachToWindow(a);
    WNDPROC_EXPECT(input.GetAttachedWindow() == a && ProcOf(a) != game);
    WNDPROC_EXPECT(SendMessageW(a, kProbe, 0, 0) == 0x5A && g_gameProbes == 1);
    input.DetachFromWindow();
    WNDPROC_EXPECT(ProcOf(a) == game);

    // 真实子类消息路径中，IME 的 VK_PROCESSKEY 必须保留 Ctrl+A 作为编辑动作，不能在上屏后重复插入字符 a。
    // In the real subclass path, IME VK_PROCESSKEY must retain Ctrl+A as an editing action and never insert character a again after commit.
    SetMessageExtraInfo(0);
    input.AttachToWindow(a);
    input.SetMenuOpen(true);
    input.SetTextEditing(true);
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    // 普通字符在 Ctrl 的按键阶段不产生编辑动作。
    // An ordinary character produces no editor action during the Ctrl keydown.
    SendMessageW(a, WM_CHAR, L'q', 0);
    const auto plainLetter = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(plainLetter.keyEvents.empty() && plainLetter.appendedUtf8.empty());
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16 |
        static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    // 输入法可能在快捷键松键后才上屏与其匹配的迟到字符。
    // The IME may commit its matching delayed character only after the shortcut releases.
    SendMessageW(a, WM_CHAR, L'a', 0);
    const auto shortcut = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(shortcut.keyEvents.size() == 1 &&
        shortcut.keyEvents.front().action == cmm::TextKeyAction::SelectAll);
    WNDPROC_EXPECT(!input.IsCtrlShortcutDown());
    // 输入法伪键上报的 AltGr+A 是真实字符，不能变成 Ctrl+A。
    // AltGr+A reported by an IME pseudo key is a real character and must not become Ctrl+A.
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_MENU, static_cast<LPARAM>(1) << 24);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_CHAR, static_cast<WPARAM>(L'\u0105'), 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0xc01e) << 16);
    SendMessageW(a, WM_KEYUP, VK_MENU, static_cast<LPARAM>(1) << 24 | static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    const auto altGrLetter = input.ConsumeTextEditEvents();
    // 普通 AltGr 字符可立即上屏，也可仅在输入记录中保留一个待插入字符。
    // A normal AltGr character may insert immediately or retain exactly one pending insertion in the text record.
    const bool immediateAltGr =
        altGrLetter.keyEvents.empty() &&
        altGrLetter.appendedUtf8 == "\xC4\x85";
    const bool deferredAltGr =
        altGrLetter.keyEvents.size() == 1 &&
        altGrLetter.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        altGrLetter.keyEvents.front().text == "\xC4\x85";
    WNDPROC_EXPECT(immediateAltGr || deferredAltGr);
    // AltGr 的 Alt 标志在按键消息中独立于窗口焦点，输入法伪字母仍只经字符消息上屏。
    // The AltGr flag in the key message is independent of window focus, and the IME pseudo letter still inserts only through its character message.
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_SYSKEYDOWN, VK_MENU, static_cast<LPARAM>(1) << 24 | static_cast<LPARAM>(1) << 29);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_CHAR, static_cast<WPARAM>(L'\u0105'), 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0xc01e) << 16);
    SendMessageW(a, WM_SYSKEYUP, VK_MENU, static_cast<LPARAM>(1) << 24 | static_cast<LPARAM>(1) << 29 |
        static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    const auto focusedAltGrLetter = input.ConsumeTextEditEvents();
    // 带 AltGr 标志的输入法伪键同样只产生一个待插入字符。
    // IME pseudo keys carrying the AltGr flag likewise produce only one pending insertion.
    const bool immediateFocusedAltGr =
        focusedAltGrLetter.keyEvents.empty() &&
        focusedAltGrLetter.appendedUtf8 == "\xC4\x85";
    const bool deferredFocusedAltGr =
        focusedAltGrLetter.keyEvents.size() == 1 &&
        focusedAltGrLetter.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        focusedAltGrLetter.keyEvents.front().text == "\xC4\x85";
    WNDPROC_EXPECT(immediateFocusedAltGr || deferredFocusedAltGr);
    // 松开字母不能松开 Ctrl，后续 Ctrl+A 仍需产生一次全选。
    // Releasing a letter must not release Ctrl; a following Ctrl+A still produces exactly one SelectAll.
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, 'B', 0);
    SendMessageW(a, WM_KEYUP, 'B', static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    WNDPROC_EXPECT(!input.IsCtrlShortcutDown());
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16 | static_cast<LPARAM>(1) << 30);
    SendMessageW(a, WM_CHAR, 0x01, 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    const auto repeatedShortcut = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(repeatedShortcut.keyEvents.size() == 1 &&
        repeatedShortcut.keyEvents.front().action == cmm::TextKeyAction::SelectAll);
    // 输入法把字符压后到 Ctrl 松键之后时，Ctrl+A 仍不得插入字母 a。
    // When the IME delays its character until after Ctrl release, Ctrl+A must still never insert letter a.
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    WNDPROC_EXPECT(!input.IsCtrlShortcutDown());
    SendMessageW(a, WM_CHAR, L'a', 0);
    const auto delayedShortcut = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(delayedShortcut.keyEvents.size() == 1 &&
        delayedShortcut.keyEvents.front().action == cmm::TextKeyAction::SelectAll &&
        delayedShortcut.appendedUtf8.empty());
    SendMessageW(a, WM_CHAR, L'\x4e2d', 0);
    const auto delayedEnd = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(delayedEnd.keyEvents.size() == 1 &&
        delayedEnd.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        delayedEnd.appendedUtf8 == "\xE4\xB8\xAD");
    // 带有效会话标记的一次迟到字符被精确拦截，同会话下一枚字符正常上屏。
    // A stale character with a valid session tag is blocked once, and the next character in that session inserts normally.
    SetMessageExtraInfo(static_cast<LPARAM>(
        cmm::kVirtualImeInputTag |
        (static_cast<ULONG_PTR>(input.GetEditSession()) << 32)));
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    SendMessageW(a, WM_CHAR, L'a', 0);
    SendMessageW(a, WM_CHAR, L'b', 0);
    SetMessageExtraInfo(0);
    const auto taggedGuard = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(taggedGuard.keyEvents.size() == 2 &&
        taggedGuard.keyEvents[0].action == cmm::TextKeyAction::SelectAll &&
        taggedGuard.keyEvents[1].action == cmm::TextKeyAction::InsertText &&
        taggedGuard.keyEvents[1].text == "b");
    SendMessageW(a, WM_CHAR, L'q', 0);
    const auto delayedNextLetter = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(delayedNextLetter.keyEvents.size() == 1 &&
        delayedNextLetter.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        delayedNextLetter.appendedUtf8 == "q");
    SendMessageW(a, WM_KEYUP, 'A', static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    WNDPROC_EXPECT(input.ConsumeTextEditEvents().keyEvents.empty());
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    const auto nextShortcut = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(nextShortcut.keyEvents.size() == 1 &&
        nextShortcut.keyEvents.front().action == cmm::TextKeyAction::SelectAll &&
        nextShortcut.appendedUtf8.empty());
    // Ctrl+A 伴随控制字符 0x01 与松键后迟到的 'a' 时，0x01 不得清掉保护，'a' 必须被吞掉
    // When Ctrl+A emits control char 0x01 plus a delayed 'a' after release, 0x01 must not clear the guard and 'a' must be swallowed
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    SendMessageW(a, WM_CHAR, 0x01, 0);
    SendMessageW(a, WM_CHAR, L'a', 0);
    const auto ctrlCharThenEcho = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(ctrlCharThenEcho.keyEvents.size() == 1 &&
        ctrlCharThenEcho.keyEvents.front().action == cmm::TextKeyAction::SelectAll &&
        ctrlCharThenEcho.appendedUtf8.empty());
    // Ctrl 先松、字母伪键后松时，仍要吞掉迟到的字符；字符随后到达后正常上屏。
    // If Ctrl releases before the IME letter, the delayed character remains blocked; a later character inserts normally.
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    SendMessageW(a, WM_CHAR, L'a', 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    const auto ctrlFirstRelease = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(ctrlFirstRelease.keyEvents.size() == 1 &&
        ctrlFirstRelease.keyEvents.front().action == cmm::TextKeyAction::SelectAll &&
        ctrlFirstRelease.appendedUtf8.empty());
    SendMessageW(a, WM_CHAR, L'a', 0);
    const auto afterLetterRelease = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(afterLetterRelease.keyEvents.size() == 1 &&
        afterLetterRelease.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        afterLetterRelease.keyEvents.front().text == "a");
    // 字母松键后新输入立即正常上屏；上一次组合的字符保护不能跨到下一按键。
    // New input inserts immediately after the letter release; the previous shortcut guard cannot affect the next key.
    SendMessageW(a, WM_CHAR, L'q', 0);
    const auto shortcutTail = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(shortcutTail.keyEvents.size() == 1 &&
        shortcutTail.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        shortcutTail.keyEvents.front().text == "q");
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x10) << 16);
    SendMessageW(a, WM_CHAR, L'q', 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x10) << 16 | static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    const auto ordinaryLetter = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(ordinaryLetter.keyEvents.size() == 1 &&
        ordinaryLetter.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        ordinaryLetter.keyEvents.front().text == "q");
    SendMessageW(a, WM_CHAR, L'\x4e2d', 0);
    const auto nextImeLetter = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(nextImeLetter.keyEvents.size() == 1 &&
        nextImeLetter.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        nextImeLetter.keyEvents.front().text == "\xE4\xB8\xAD");
    // ASCII IME 字母的伪键码不能继承此前发现的 Ctrl 残留状态。
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYUP, VK_CONTROL, static_cast<LPARAM>(1) << 30 | static_cast<LPARAM>(1) << 31);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    SendMessageW(a, WM_CHAR, L'b', 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x1e) << 16);
    const auto asciiImeLetter = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(asciiImeLetter.keyEvents.size() == 1 &&
        asciiImeLetter.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        asciiImeLetter.keyEvents.front().text == "b");
    // UTF-16 代理项对通过 ContinueUnicode 消息插入时，不能丢失也不能触发未定义位移。
    // A UTF-16 surrogate pair delivered through the ContinueUnicode message must insert intact without an undefined shift.
    SendMessageW(a, WM_UNICHAR, 0x1f600, 0);
    const auto supplementaryLetter = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(supplementaryLetter.keyEvents.size() == 1 &&
        supplementaryLetter.keyEvents.front().action == cmm::TextKeyAction::InsertText &&
        supplementaryLetter.keyEvents.front().text == "\xF0\x9F\x98\x80");
    // 输入法激活时 Ctrl+方向键仍执行编辑器的光标移动。
    // With IME active, Ctrl+arrow keys still move the editor caret.
    constexpr LPARAM kLeftArrowLParam = (static_cast<LPARAM>(0x4b) << 16) | (static_cast<LPARAM>(1) << 24);
    constexpr LPARAM kRightArrowLParam = (static_cast<LPARAM>(0x4d) << 16) | (static_cast<LPARAM>(1) << 24);
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, kLeftArrowLParam);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, kLeftArrowLParam | (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31));
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, kRightArrowLParam);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, kRightArrowLParam | (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31));
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    const auto imeNavigation = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(imeNavigation.keyEvents.size() == 2 &&
        imeNavigation.keyEvents[0].action == cmm::TextKeyAction::MoveLeft &&
        imeNavigation.keyEvents[1].action == cmm::TextKeyAction::MoveRight);
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, kRightArrowLParam);
    SendMessageW(a, WM_CHAR, L'd', 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, kRightArrowLParam | (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31));
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    const auto editorNavigation = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(editorNavigation.keyEvents.size() == 1 &&
        editorNavigation.keyEvents.front().action == cmm::TextKeyAction::MoveRight);
    // 输入法激活时 Ctrl+C/X/V 必须触发复制/剪切/粘贴，且不得插入延迟字符 c/x/v。
    // With IME active, Ctrl+C/X/V must trigger Copy/Cut/Paste without inserting delayed c/x/v characters.
    SendMessageW(a, WM_KEYDOWN, VK_CONTROL, 0);
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x2e) << 16);
    SendMessageW(a, WM_CHAR, L'c', 0);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x2e) << 16 | (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31));
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x2d) << 16);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x2d) << 16 | (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31));
    SendMessageW(a, WM_KEYDOWN, VK_PROCESSKEY, static_cast<LPARAM>(0x2f) << 16);
    SendMessageW(a, WM_KEYUP, VK_PROCESSKEY, static_cast<LPARAM>(0x2f) << 16 | (static_cast<LPARAM>(1) << 30) | (static_cast<LPARAM>(1) << 31));
    SendMessageW(a, WM_KEYUP, VK_CONTROL, 0);
    SendMessageW(a, WM_CHAR, L'v', 0);
    const auto imeClipboard = input.ConsumeTextEditEvents();
    WNDPROC_EXPECT(imeClipboard.keyEvents.size() == 3 &&
        imeClipboard.keyEvents[0].action == cmm::TextKeyAction::Copy &&
        imeClipboard.keyEvents[1].action == cmm::TextKeyAction::Cut &&
        imeClipboard.keyEvents[2].action == cmm::TextKeyAction::Paste &&
        imeClipboard.appendedUtf8.empty());
    input.SetTextEditing(false);
    input.DetachFromWindow();
    Pump();

    // 编辑结束后，带会话标记的输入法按键不能被当成菜单开关键。
    // After editing ends, a tagged IME key cannot act as the menu toggle key.
    input.AttachToWindow(a);
    input.SetMenuOpen(false);
    input.SetTextEditing(false);
    input.ConsumePendingActions();
    const ULONG_PTR savedSessionExtraInfo = GetMessageExtraInfo();
    SetMessageExtraInfo(static_cast<LPARAM>(cmm::kVirtualImeInputTag));
    SendMessageW(a, WM_KEYDOWN, VK_F5, 0);
    SendMessageW(a, WM_KEYUP, VK_F5, 0);
    SetMessageExtraInfo(savedSessionExtraInfo);
    WNDPROC_EXPECT(input.ConsumePendingActions().empty() && !input.IsMenuOpen());
    WNDPROC_EXPECT(!cmm::ShouldSwallowVirtualImeInput(
        static_cast<LPARAM>(cmm::kVirtualImeInputTag), true, 0));
    WNDPROC_EXPECT(cmm::ShouldSwallowVirtualImeInput(
        static_cast<LPARAM>(cmm::kVirtualImeInputTag | (static_cast<ULONG_PTR>(1) << 32)), false, 0));
    WNDPROC_EXPECT(cmm::ShouldSwallowVirtualImeInput(
        static_cast<LPARAM>(cmm::kVirtualImeInputTag | (static_cast<ULONG_PTR>(1) << 32)), true, 2));
    WNDPROC_EXPECT(cmm::ShouldGuardVirtualImeCharacter(
        static_cast<LPARAM>(cmm::kVirtualImeInputTag | (static_cast<ULONG_PTR>(1) << 32)),
        true, 1, L'A', 1u));
    WNDPROC_EXPECT(cmm::ShouldGuardVirtualImeCharacter(
        static_cast<LPARAM>(cmm::kVirtualImeInputTag | (static_cast<ULONG_PTR>(1) << 32)),
        true, 1, L'a', 1u));
    WNDPROC_EXPECT(!cmm::ShouldGuardVirtualImeCharacter(
        static_cast<LPARAM>(cmm::kVirtualImeInputTag | (static_cast<ULONG_PTR>(2) << 32)),
        true, 1, L'A', 1u));
    WNDPROC_EXPECT(!cmm::ShouldGuardVirtualImeCharacter(
        static_cast<LPARAM>(cmm::kVirtualImeInputTag | (static_cast<ULONG_PTR>(1) << 32)),
        true, 1, L'A', 0u));
    WNDPROC_EXPECT(!input.ReleaseSyntheticAltGrControl(1u, true, true, 1u));
    WNDPROC_EXPECT(input.ReleaseSyntheticAltGrControl(3u, true, true, 1u) == 2u);
    WNDPROC_EXPECT(input.ReleaseSyntheticAltGrControl(3u, true, true, 2u) == 1u);
    WNDPROC_EXPECT(!input.ReleaseSyntheticAltGrControl(0x11u, false, true, 1u));
    WNDPROC_EXPECT(input.ReleaseSyntheticAltGrControl(0x13u, false, true, 1u) == 2u);
    input.DetachFromWindow();
    Pump();

    // 第三方子类压在上面：摘除后游戏窗口过程仍收到全部消息，且不再吞输入
    // A third-party subclass on top: after detaching, the game's proc still receives every message and nothing is swallowed
    input.AttachToWindow(a);
    const LONG_PTR ours = ProcOf(a);
    g_foreignNext = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(a, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&ForeignProc)));
    WNDPROC_EXPECT(reinterpret_cast<LONG_PTR>(g_foreignNext) == ours);
    input.SetMenuOpen(true);
    SendMessageW(a, WM_KEYDOWN, 'A', 0);
    WNDPROC_EXPECT(g_gameKeys == 0);
    input.DetachFromWindow();
    Pump();
    WNDPROC_EXPECT(ProcOf(a) == reinterpret_cast<LONG_PTR>(&ForeignProc));
    WNDPROC_EXPECT(SendMessageW(a, kProbe, 0, 0) == 0x5A && g_gameProbes == 2);
    SendMessageW(a, WM_KEYDOWN, 'A', 0);
    WNDPROC_EXPECT(g_gameKeys == 1);

    // A -> B -> A：重新附加复用保存的原窗口过程，不会把第三方子类当作原过程而回绕到自身
    // A -> B -> A: re-attaching reuses the stored original instead of chaining onto the foreign proc and recursing
    input.AttachToWindow(b);
    input.AttachToWindow(a);
    WNDPROC_EXPECT(input.GetAttachedWindow() == a);
    WNDPROC_EXPECT(ProcOf(a) == reinterpret_cast<LONG_PTR>(&ForeignProc));
    const int foreignBefore = g_foreignCalls;
    WNDPROC_EXPECT(SendMessageW(a, kProbe, 0, 0) == 0x5A && g_gameProbes == 3 && g_foreignCalls == foreignBefore + 1);
    input.SetMenuOpen(true);
    SendMessageW(a, WM_KEYDOWN, 'A', 0);
    WNDPROC_EXPECT(g_gameKeys == 1);
    input.SetMenuOpen(false);
    Pump();

    // 摘除时同步恢复光标与 IME，私有消息不会在摘除后落到游戏窗口过程
    // Detaching restores cursor and IME synchronously; no private message lands in the game's proc after unhooking
    input.AttachToWindow(b);
    input.SetMenuOpen(true);
    input.SetTextEditing(true);
    Pump();
    g_gamePrivateMessages = 0;
    input.DetachFromWindow();
    Pump();
    WNDPROC_EXPECT(ProcOf(b) == game && g_gamePrivateMessages == 0 && !input.IsTextEditing());

    // 跨线程摘除（渲染线程路径）：恢复通过同步发送完成
    // Cross-thread detach (the render-thread path): the restores complete through synchronous sends
    input.AttachToWindow(b);
    input.SetMenuOpen(true);
    Pump();
    std::atomic<bool> done{false};
    std::thread worker([&] { input.DetachFromWindow(); done.store(true); });
    while (!done.load()) {
        Pump();
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
    }
    worker.join();
    Pump();
    WNDPROC_EXPECT(ProcOf(b) == game && g_gamePrivateMessages == 0 && !input.IsMenuOpen());

    // 第三方子类自行卸载后我们重新位于顶部，仍为纯转发
    // After the foreign subclass unhooks itself we are on top again, still a pure pass-through
    SetWindowLongPtrW(a, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(g_foreignNext));
    WNDPROC_EXPECT(SendMessageW(a, kProbe, 0, 0) == 0x5A && g_gameProbes == 4);
    DestroyWindow(a);
    DestroyWindow(b);
    input.Reset();
    if (SUCCEEDED(apartment)) CoUninitialize();
    std::printf("[PASS] TestWndProcSubclassChain\n");
    return 0;
}
