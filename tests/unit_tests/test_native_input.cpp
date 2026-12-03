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
    BYTE original[256]{};
    INPUT_CHECK(readKeys(original));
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
        BYTE* original;
        ~Cleanup() {
            SetKeyboardState(original);
            input.SetMenuOpen(false);
            input.DetachFromWindow();
            DestroyWindow(window);
            FreeLibrary(fixture);
        }
    } cleanup{input, window, fixture, original};
    INPUT_CHECK(window && externalKey && externalKeys);
    input.AttachToWindow(window);
    input.SetMenuOpen(true);
    BYTE held[256]{};
    held[VK_F9] = 0x80;
    INPUT_CHECK(SetKeyboardState(held));
    // 宿主动态调用保留真实状态，外部 DLL 的相同调用必须被清零。
    // Dynamic host calls retain the real state while the same calls from an external DLL must be zeroed.
    INPUT_CHECK((readKey(VK_F9) & 0x8000) != 0);
    INPUT_CHECK(externalKey(VK_F9) == 0);
    BYTE filtered[256]{};
    INPUT_CHECK(externalKeys(filtered));
    INPUT_CHECK(std::all_of(std::begin(filtered), std::end(filtered), [](BYTE key) { return key == 0; }));
    INPUT_CHECK(readKeys(filtered) && (filtered[VK_F9] & 0x80));
    input.SetMenuOpen(false);
    INPUT_CHECK((externalKey(VK_F9) & 0x8000) != 0);
    std::printf("[PASS] TestNativeInputIsolation\n");
    return 0;
}
