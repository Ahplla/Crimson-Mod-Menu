#include "overlay/cmm_dcomp_backend.h"
#include "overlay/cmm_dcomp_render_target.h"
#include <d2d1_1.h>
#include <wrl/client.h>

#include <cstdio>
#include <thread>

// 文件用途：验证 Crimson Route 独立 DirectComposition 后端复用 CMM 配置入口并拒绝空游戏窗口。
// File purpose: verify the Crimson Route independent DirectComposition backend reuses the CMM configuration entry and rejects a null game window.
namespace cmm {
namespace {
constexpr UINT kProbeMessage = WM_APP + 1;
LRESULT CALLBACK ProbeProcedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == kProbeMessage) return 73;
    return DefWindowProcW(window, message, wParam, lParam);
}

// 从另一线程给宿主发送同步消息。普通句柄等待会让发送方超时。
// Send a synchronous message to the host from another thread. A plain handle wait makes the sender time out.
bool VerifyWorkerMessageDispatch() {
    WNDCLASSW cls{};
    cls.hInstance = GetModuleHandleW(nullptr);
    cls.lpfnWndProc = ProbeProcedure;
    cls.lpszClassName = L"CrimsonModMenu.DcompWorkerTest";
    if (!RegisterClassW(&cls)) return false;
    HWND window = CreateWindowExW(0, cls.lpszClassName, L"", 0, 0, 0, 0, 0,
                                  HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
    HANDLE done = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    bool ok = false;
    if (window && done) {
        bool replied = false;
        std::thread sender([&] {
            DWORD_PTR reply = 0;
            replied = SendMessageTimeoutW(window, kProbeMessage, 0, 0, SMTO_BLOCK,
                                          1000, &reply) && reply == 73;
            SetEvent(done);
        });
        const DWORD result = DcompBackend::WaitForWorkerEvents(1, &done, 3000);
        sender.join();
        ok = replied && result == WAIT_OBJECT_0 &&
             DcompBackend::WaitForWorkerEvents(1, &done, 16) == WAIT_TIMEOUT;
    }
    if (done) CloseHandle(done);
    if (window) DestroyWindow(window);
    UnregisterClassW(cls.lpszClassName, cls.hInstance);
    return ok;
}
}
struct DcompBackendTestAccess {
    static bool VerifyDiscovery() {
        HINSTANCE module = GetModuleHandleW(nullptr);
        const wchar_t* gameClass = L"CrimsonModMenu.GameWindowTest";
        const wchar_t* hostClass = L"CrimsonModMenu.IndependentOverlayHost";
        WNDCLASSW cls{};
        cls.lpfnWndProc = ProbeProcedure;
        cls.hInstance = module;
        cls.lpszClassName = gameClass;
        if (!RegisterClassW(&cls)) return false;
        HWND auxiliary = CreateWindowExW(WS_EX_TOOLWINDOW, gameClass, L"", WS_POPUP,
            -600, -600, 192, 144, nullptr, nullptr, module, nullptr);
        HWND game = CreateWindowExW(0, gameClass, L"", WS_POPUP,
            -600, -600, 120, 80, nullptr, nullptr, module, nullptr);
        HWND captured = CreateWindowExW(0, gameClass, L"", WS_POPUP,
            -600, -600, 64, 48, nullptr, nullptr, module, nullptr);
        bool valid = auxiliary && game && captured;
        int prepares = 0;
        HWND preparedWindow = nullptr;
        auto prepare = [&](HWND hwnd) {
            preparedWindow = hwnd;
            ++prepares;
            return false;
        };
        if (valid) {
            ShowWindow(auxiliary, SW_SHOWNOACTIVATE);
            DcompBackend backend;
            backend.Configure(module, prepare, {});
            backend.Tick(nullptr, true);
            valid = !backend.GameWindow() && prepares == 0;
        }
        if (valid) {
            // 注册冲突的宿主类以模拟图形宿主初始化失败，帧准备不应启用输入。
            // Occupy the host class to force host initialization failure and verify frame preparation cannot enable input.
            ShowWindow(game, SW_SHOWNOACTIVATE);
            cls.lpszClassName = hostClass;
            valid = RegisterClassW(&cls) != 0;
            if (valid) {
                DcompBackend backend;
                backend.Configure(module, prepare, {});
                backend.Tick(nullptr, true);
                valid = !backend.GameWindow() && prepares == 0;
                backend.Release();
                valid = UnregisterClassW(hostClass, module) && valid;
            }
        }
        if (valid) {
            DcompBackend backend;
            backend.Configure(module, prepare, {});
            backend.Tick(nullptr, true);
            valid = backend.GameWindow() == game && preparedWindow == game && prepares == 1;
            ShowWindow(captured, SW_SHOWNOACTIVATE);
            backend.Tick(captured, true);
            valid = valid && backend.GameWindow() == captured && preparedWindow == captured && prepares == 2;
        }
        if (captured) DestroyWindow(captured);
        if (game) DestroyWindow(game);
        if (auxiliary) DestroyWindow(auxiliary);
        UnregisterClassW(gameClass, module);
        return valid;
    }

    static bool Verify() {
        DcompBackend backend;
        bool rendered = false;
        backend.Configure(GetModuleHandleW(nullptr),
            [](HWND) { return true; },
            [&rendered](ID2D1RenderTarget* target, float, float) {
                rendered = target != nullptr;
                return true;
            });
        backend.Tick();
        if (rendered || backend.GameWindow() || backend.Create(nullptr, 64, 48)) return false;
        const HWND parent = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, L"STATIC", L"",
            WS_POPUP | WS_VISIBLE, -512, -512, 64, 48, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!parent) return false;
        struct WindowScope { HWND hwnd; ~WindowScope() { DestroyWindow(hwnd); } } scope{parent};
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> firstTarget;
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
        int draws = 0;
        bool valid = true;
        bool active = true;
        backend.Configure(GetModuleHandleW(nullptr), [&](HWND) { return active; },
            [&](ID2D1RenderTarget* target, float width, float height) {
                cr_output::DcompTargetEntry entry{};
                RECT client{};
                GetClientRect(parent, &client);
                valid = valid && cr_output::GetDcompTargetEntry(&entry) && entry.target == target &&
                        entry.writeFactory && width == client.right && height == client.bottom;
                if (!firstTarget) {
                    firstTarget = target;
                    valid = valid && SUCCEEDED(target->CreateSolidColorBrush(
                        D2D1::ColorF(D2D1::ColorF::White), &brush));
                }
                valid = valid && firstTarget.Get() == target;
                if (brush) target->FillRectangle(D2D1::RectF(0, 0, width, height), brush.Get());
                ++draws;
                return true;
            });
        if (!backend.Create(parent, 64, 48)) return false;
        backend.Tick();
        backend.Tick();
        active = false;
        backend.Tick();
        active = true;
        if (!SetWindowPos(parent, nullptr, 0, 0, 96, 72, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
            return false;
        backend.Tick();
        backend.Tick();
        cr_output::DcompTargetEntry entry{};
        backend.Release();
        return valid && draws == 4 && !cr_output::GetDcompTargetEntry(&entry);
    }
};
}

int TestDcompBackend() {
    const bool result = cmm::VerifyWorkerMessageDispatch() && cmm::DcompBackendTestAccess::VerifyDiscovery() &&
                        cmm::DcompBackendTestAccess::Verify();
    std::printf("[%s] TestDcompBackend\n", result ? "PASS" : "FAIL");
    return result ? 0 : 1;
}
