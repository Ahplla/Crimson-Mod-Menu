#pragma once

#include <windows.h>
#include <atomic>
#include <cstdint>
#include "cmm_dcomp_backend.h"
#include "ui/cmm_ui_widgets.h"

// 本文件：cmm::Overlay 叠加层宿主类声明 —— 安装 DXGI Present 钩子、驱动后台输入维护线程并管理菜单开关状态
// This file: declares the cmm::Overlay host class — installs the DXGI Present hook, drives the background input thread, and manages menu open/close state.

namespace cmm {

// DXGI Present Hook 叠加层宿主（复用 CrimsonRoute 同款 D3D12 原生 DIB 上传合成 + Streamline 解包 + HDR/SDR 支持）
// Overlay host for the DXGI Present hook (reuses CrimsonRoute's D3D12 native DIB-upload compositor + Streamline unwrap + HDR/SDR support)
class Overlay {
public:
    // 单例访问器
    // Singleton accessor
    static Overlay& Instance();

    // 安装 DXGI Factory / SwapChain / Present 钩子并启动后台输入维护线程
    // Install the DXGI Factory / SwapChain / Present hooks and start the background input maintenance thread
    bool Start(HMODULE selfModule);
    // 停止钩子与后台线程并释放相关资源
    // Stop the hooks and the background thread and release related resources
    bool Stop();

    CrimsonOverlayBackend GetOverlayBackend() const noexcept {
        return m_backend.load(std::memory_order_acquire);
    }

    // 菜单开启/关闭状态控制
    // Menu open/close state control
    bool IsOpen() const noexcept { return m_isOpen.load(std::memory_order_acquire); }
    bool IsClosing() const noexcept { return m_isClosing.load(std::memory_order_acquire); }
    // 热键与宿主交互界面共享隔离边界，包含待打开请求和退出淡出。
    // Hotkeys share the host interaction isolation boundary, including pending opens and exit fades.
    bool BlocksModHotkeys() const;
    // 打开菜单
    // Open the menu
    void Open();
    // 模组从任意线程请求显示页面，实际打开在下一次 Present 上完成。
    // Mods may request a page from any thread; opening occurs on the next Present.
    void RequestOpen() noexcept { m_openRequested.store(true, std::memory_order_release); }
    // 开始关闭菜单（播放淡出动画，同时立即释放游戏输入）
    // Begin closing the menu (plays fade-out animation while releasing game input immediately)
    void Close();
    // 淡出动画结束，彻底停止菜单渲染
    // Fade-out animation finished; stop rendering the menu
    void FinishClose();
    // 每帧在输入采样前统一更新菜单或弹窗的输入隔离。
    // Update input isolation for menus or dialogs before each frame's input sampling.
    void PrepareDialogs();
    // 切换菜单开关（带 250ms 防抖）
    // Toggle the menu (with a 250 ms debounce)
    void ToggleOpen();
    // 打开轮盘快捷菜单：与菜单相同地隔离游戏输入，并把光标移到轮盘中心。
    // Open the radial quick menu: isolate game input like the menu and move the cursor to the wheel center.
    void OpenRadial();
    // 轮盘淡出结束：交还输入（菜单或弹窗仍需要时保持隔离）。
    // Radial fade-out finished: hand input back (isolation stays while the menu or a dialog still needs it).
    void FinishRadialClose();
    bool IsRadialVisible() const;

    // 获取捕获到的游戏窗口句柄
    // Get the captured game window handle
    HWND GetGameWindow() const noexcept { return m_gameWindow.load(std::memory_order_acquire); }

private:
    std::atomic<bool> m_openRequested{false};
    Overlay() = default;
    ~Overlay() { Stop(); }

    // 后台线程入口（线程内初始化 COM）
    // Background thread entry (initializes COM inside the thread)
    static DWORD WINAPI WorkerThreadEntry(void* param);
    // 后台线程主循环：轮询后加载的 Streamline 并同步捕获到的游戏窗口
    // Background loop: polls late-loaded Streamline and syncs the captured game window
    void WorkerLoop();

    // 自身模块句柄（用于定位嵌入资源）
    // Handle of this module (used to locate embedded resources)
    HMODULE            m_selfModule = nullptr;
    std::atomic<CrimsonOverlayBackend> m_backend{CRIMSON_OVERLAY_BACKEND_UNKNOWN};
    bool UsesComposition() const noexcept { return GetOverlayBackend() == CRIMSON_OVERLAY_BACKEND_DIRECT_COMPOSITION; }
    DcompBackend       m_composition;
    // 后台维护线程句柄
    // Background maintenance thread handle
    HANDLE             m_workerThread = nullptr;
    // 停止信号事件
    // Stop signal event
    HANDLE             m_stopEvent = nullptr;
    // 菜单是否处于打开状态
    // Whether the menu is currently open
    std::atomic<bool>  m_isOpen{false};
    // 菜单是否正在播放关闭淡出动画
    // Whether the menu is playing its close fade-out animation
    std::atomic<bool>  m_isClosing{false};
    // 正在停止标志（保证 Stop 只执行一次）
    // Stopping flag (ensures Stop runs only once)
    std::atomic<bool>  m_stopping{false};
    std::atomic<bool>  m_stopSafe{false};
    // 捕获到的游戏窗口
    // Captured game window
    std::atomic<HWND>  m_gameWindow{nullptr};
    // 每帧准备回调的累计调用次数，后台线程用它判断准备回调是否真的被执行
    // Cumulative per-frame prepare calls; the worker uses it to tell whether the prepare callback ever runs
    std::atomic<std::uint64_t> m_prepareCalls{0};
    // 打开请求被丢弃时的最近一次日志节拍，用于限频（0 表示尚未记录）
    // Tick of the latest dropped open-request log, used for rate limiting (0 means nothing logged yet)
    ULONGLONG          m_lastDroppedOpenTick = 0;
    // 准备回调缺席告警是否已经发出，保证每次会话最多记录一次
    // Whether the missing prepare-callback warning was emitted, so each session logs it at most once
    bool               m_prepareAbsentLogged = false;
    // 常驻打开请求被丢弃是否已经记录，避免未消费的请求每帧刷屏
    // Whether a persistently dropped open request was already logged, so an unconsumed request cannot spam
    bool               m_requestDroppedLogged = false;
    // 上次切换开关的 GetTickCount64 节拍，用于防抖
    // Tick count of the last toggle, used for debouncing
    ULONGLONG          m_lastToggleTick = 0;
    ui::HoldGesture    m_radialOpenHold{};
    bool               m_radialHoldPending = false;
    ULONGLONG          m_radialPromptAppearTick = 0;
    ULONGLONG          m_radialPromptDisappearTick = 0;
    float              m_radialPromptAlpha = 0.0f;
};

} // namespace cmm
