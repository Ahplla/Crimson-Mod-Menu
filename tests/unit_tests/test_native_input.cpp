#include "overlay/cmm_overlay_input.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>

#define INPUT_CHECK(value) do { if (!(value)) { std::printf("[FAIL] NativeInput:%d: %s\n", __LINE__, #value); return 1; } } while (false)

int TestNativeInputIsolation() {
    const auto user32 = GetModuleHandleW(L"user32.dll");
    const auto readKey = reinterpret_cast<SHORT(WINAPI*)(int)>(GetProcAddress(user32, "GetKeyState"));
    const auto readKeys = reinterpret_cast<BOOL(WINAPI*)(PBYTE)>(GetProcAddress(user32, "GetKeyboardState"));
    INPUT_CHECK(readKey && readKeys);
    const HMODULE fixture = LoadLibraryW(L"cmm_api_query_host.dll");
    INPUT_CHECK(fixture);
    const auto externalKey = reinterpret_cast<SHORT(*)(int)>(GetProcAddress(fixture, "CmmFixture_ReadKeyState"));
    const auto externalKeys = reinterpret_cast<BOOL(*)(PBYTE)>(GetProcAddress(fixture, "CmmFixture_ReadKeyboardState"));
    const HWND window = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 1, 1, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
    auto& input = cmm::OverlayInput::Instance();
    struct Cleanup {
        cmm::OverlayInput& input;
        HWND window;
        HMODULE fixture;
        ~Cleanup() {
            input.SetMenuOpen(false);
            input.DetachFromWindow();
            DestroyWindow(window);
            FreeLibrary(fixture);
        }
    } cleanup{input, window, fixture};
    INPUT_CHECK(window && externalKey && externalKeys);
    input.AttachToWindow(window);
    // SetKeyboardState 成功后也可能读不到模拟按键。仅在当前测试线程提供可控样本。
    // The F9 read sometimes returned zero even when SetKeyboardState succeeded. Supply a local sample.
    using Input = cmm::OverlayInput;
    Input::QueuedKeyState held{};
    held[VK_F9] = 0x80;
    held[VK_CAPITAL] = 1;
    struct RestoreKeys {
        const Input::QueuedKeyState* previous;
        ~RestoreKeys() { Input::SetQueuedKeyStateForTests(previous); }
    } restore{Input::SetQueuedKeyStateForTests(&held)};

    Input::QueuedKeyState filtered{};
    INPUT_CHECK((externalKey(VK_F9) & 0x8000) != 0);
    INPUT_CHECK(externalKeys(filtered.data()) && filtered == held);
    input.SetMenuOpen(true);
    // 打开菜单投递的是光标消息，不能被卸载输入法的分支截走并返回 1。
    // The posted cursor message must not enter the IME detach branch and return 1.
    MSG message{};
    INPUT_CHECK(PeekMessageW(&message, window, WM_APP, WM_APP + 0x4ff, PM_REMOVE));
    INPUT_CHECK(DispatchMessageW(&message) == 0);
    // 宿主可见按下和切换状态，外部 DLL 在菜单打开时必须读到零。
    // The host sees both the down and toggle bits. The DLL must see zeros while the menu is open.
    INPUT_CHECK((readKey(VK_F9) & 0x8000) != 0);
    INPUT_CHECK((readKey(VK_CAPITAL) & 1) != 0);
    INPUT_CHECK(externalKey(VK_F9) == 0);
    INPUT_CHECK(externalKey(VK_CAPITAL) == 0);
    INPUT_CHECK(externalKeys(filtered.data()));
    INPUT_CHECK(std::all_of(std::begin(filtered), std::end(filtered), [](BYTE key) { return key == 0; }));
    INPUT_CHECK(readKeys(filtered.data()) && filtered == held);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    INPUT_CHECK(GetCapture() == window);
    SendMessageW(window, WM_LBUTTONUP, 0, 0);
    INPUT_CHECK(!GetCapture());
    // 游戏或系统已在同一窗口取得捕获，菜单松键与延迟恢复都必须保留它。
    // Keep capture acquired by the game or OS on the same window through button-up and deferred restore.
    SetCapture(window);
    SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, 0);
    SendMessageW(window, WM_LBUTTONUP, 0, 0);
    INPUT_CHECK(GetCapture() == window);
    input.SetMenuOpen(false);
    INPUT_CHECK(PeekMessageW(&message, window, WM_APP + 0x433, WM_APP + 0x433, PM_REMOVE));
    INPUT_CHECK(DispatchMessageW(&message) == 0);
    INPUT_CHECK(GetCapture() == window);
    ReleaseCapture();
    INPUT_CHECK((externalKey(VK_F9) & 0x8000) != 0);
    filtered.fill(0);
    INPUT_CHECK(externalKeys(filtered.data()) && filtered == held);
    held[VK_F9] = 0;
    INPUT_CHECK(readKey(VK_F9) == 0 && externalKey(VK_F9) == 0);
    INPUT_CHECK((externalKey(VK_CAPITAL) & 1) != 0);
    INPUT_CHECK(externalKeys(filtered.data()) && filtered == held);

    // 验证菜单期间游戏调用 ShowCursor(TRUE) 的净差值在关闭时得到补偿，以及设备切回键鼠时刷新光标消息。
    // Verify ShowCursor(TRUE) suppressed during the menu is compensated on close, and device switching posts cursor refresh.
    const auto readShowCount = []() {
        const int c = ShowCursor(TRUE);
        ShowCursor(FALSE);
        return c - 1;
    };
    const int baselineShow = readShowCount();
    if (baselineShow >= 0) {
        for (int i = 0; i <= baselineShow; ++i) ShowCursor(FALSE);
    }
    const int hiddenCount = readShowCount();
    INPUT_CHECK(hiddenCount < 0);

    input.SetActiveDevice(cmm::InputDevice::Gamepad);
    input.SetMenuOpen(true);
    while (PeekMessageW(&message, window, WM_APP, WM_APP + 0x4ff, PM_REMOVE)) DispatchMessageW(&message);
    input.SetActiveDevice(cmm::InputDevice::KeyboardMouse);
    INPUT_CHECK(PeekMessageW(&message, window, WM_APP + 0x43c, WM_APP + 0x43c, PM_REMOVE));
    INPUT_CHECK(DispatchMessageW(&message) == 0);

    // 模拟游戏线程在菜单打开期间通过 user32!ShowCursor(TRUE) 请求显示光标（外部调用经由 Detour 被屏蔽累计）
    // Simulate the game calling user32!ShowCursor(TRUE) while open (accumulated by the detour)
    auto externalShowCursor = reinterpret_cast<int(WINAPI*)(BOOL)>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "ShowCursor"));
    INPUT_CHECK(externalShowCursor != nullptr);
    externalShowCursor(TRUE);

    input.SetMenuOpen(false);
    while (PeekMessageW(&message, window, WM_APP, WM_APP + 0x4ff, PM_REMOVE)) DispatchMessageW(&message);
    INPUT_CHECK(readShowCount() == hiddenCount + 1);
    while (readShowCount() < baselineShow) ShowCursor(TRUE);
    while (readShowCount() > baselineShow) ShowCursor(FALSE);

    std::printf("[PASS] TestNativeInputIsolation\n");
    return 0;
}
