#include "overlay/cmm_dcomp_backend.h"

#include <cstdio>

// 文件用途：验证 Crimson Route 独立 DirectComposition 后端复用 CMM 配置入口并拒绝空游戏窗口。
// File purpose: verify the Crimson Route independent DirectComposition backend reuses the CMM configuration entry and rejects a null game window.
namespace cmm {
struct DcompBackendTestAccess {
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
        return !rendered && backend.GameWindow() == nullptr &&
               !backend.Create(nullptr, 64, 48);
    }
};
}

int TestDcompBackend() {
    const bool result = cmm::DcompBackendTestAccess::Verify();
    std::printf("[%s] TestDcompBackend\n", result ? "PASS" : "FAIL");
    return result ? 0 : 1;
}
