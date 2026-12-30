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
    input.SetMenuOpen(false);
    INPUT_CHECK(PeekMessageW(&message, window, WM_APP + 0x433, WM_APP + 0x433, PM_REMOVE));
    INPUT_CHECK(DispatchMessageW(&message) == 0);
    INPUT_CHECK((externalKey(VK_F9) & 0x8000) != 0);
    filtered.fill(0);
    INPUT_CHECK(externalKeys(filtered.data()) && filtered == held);
    held[VK_F9] = 0;
    INPUT_CHECK(readKey(VK_F9) == 0 && externalKey(VK_F9) == 0);
    INPUT_CHECK((externalKey(VK_CAPITAL) & 1) != 0);
    INPUT_CHECK(externalKeys(filtered.data()) && filtered == held);
    std::printf("[PASS] TestNativeInputIsolation\n");
    return 0;
}
