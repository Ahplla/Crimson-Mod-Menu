#pragma once

#include "hook/cmm_present_backend.h"

#include <dcomp.h>

#include <memory>

// 本文件声明由 Crimson Route 生命周期驱动的 DirectComposition 输出后端。
// This file declares the DirectComposition output backend driven by the Crimson Route lifecycle.
namespace cmm {

// DirectComposition 输出保留 CMM 的渲染回调与菜单状态，窗口、设备和 surface 由 Crimson Route 后端管理。
// DirectComposition output keeps the CMM render callback and menu state while the Crimson Route backend owns its window, device and surface.
class DcompBackend {
#ifdef CMM_UNIT_TESTS
    friend struct DcompBackendTestAccess;
#endif
public:
    DcompBackend();
    ~DcompBackend();
    DcompBackend(const DcompBackend&) = delete;
    DcompBackend& operator=(const DcompBackend&) = delete;

    // 配置宿主模块、帧准备与 CMM 渲染回调。
    // Configure the host module, frame preparation and CMM render callback.
    void Configure(HMODULE module, std::function<bool(HWND)> prepare, hook::PresentRenderCallback render);
    // 在宿主工作线程维护 Crimson Route 独立透明窗口与内容。
    // Maintain the Crimson Route independent transparent window and content on the host worker.
    void Tick();
    // 在下一次合成更新前派发宿主线程消息，同时等待停止和维护事件。
    // Dispatch host thread messages while waiting for stop and maintenance events before the next composition tick.
    static DWORD WaitForWorkerEvents(DWORD count, const HANDLE* events, DWORD timeoutMs);
    // 释放 Crimson Route DirectComposition 设备、surface 和窗口。
    // Release the Crimson Route DirectComposition device, surface and window.
    void Release();
    // 返回当前捕获的游戏窗口。
    // Return the currently captured game window.
    HWND GameWindow() const noexcept;

private:
    void Tick(HWND captured, bool allowDiscovery);
    bool Create(HWND game, UINT width, UINT height);
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace cmm
