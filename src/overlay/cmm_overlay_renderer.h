#pragma once

#include "ui/cmm_ui_controller.h"
#include "core/cmm_log.h"

#include "rendering/cmm_gfx.h"
#include "rendering/cmm_gfx.h"
#include <windows.h>

#include <cstddef>
#include <string>

// 本文件：OverlayRenderer 对外门面声明 —— 将渲染/状态查询调用委托给内部 ui::UiController
// This file: declares the OverlayRenderer facade — forwards render/state calls to the internal ui::UiController.

namespace cmm {

// 叠加层 UI 渲染器对外门面（内部委托给组件化 ui::UiController）
// Facade of the overlay UI renderer (internally delegates to the componentized ui::UiController)
class OverlayRenderer {
public:
    // 单例访问器
    // Singleton accessor
    static OverlayRenderer& Instance();

    // 初始化渲染器（自身模块句柄）；绘制目标与字体栈改为每帧由合成层提供。
    // Initialize the renderer (own module handle); the drawing target and font stack are supplied per frame by the compositor.
    bool Initialize(HMODULE selfModule);
    // 释放渲染资源
    // Release render resources
    void Release();

    // 渲染一帧菜单到指定渲染目标
    // Render one menu frame to the given render target
    bool RenderFrame(gfx::Surface* dc, float screenWidth, float screenHeight,
                     const std::string& currentLanguage);

    // 是否处于模组详情页
    // Whether the mod detail page is active
    bool IsInDetail() const noexcept { return m_controller.IsInDetail(); }
    // 当前页签索引
    // Current tab index
    std::size_t GetCurrentTabIndex() const noexcept { return m_controller.GetCurrentTabIndex(); }
    // 当前选中行索引
    // Current selected row index
    std::size_t GetSelectedRowIndex() const noexcept { return m_controller.GetSelectedRowIndex(); }
    // 返回模组列表页
    // Return to the mod list page
    void ReturnToModList() { m_controller.ReturnToModList(); }
    // 菜单打开通知（用于播放打开动画等）
    // Menu-opened notification (used to trigger the open animation)
    void NotifyOpened() { m_controller.NotifyOpened(); }
    // 菜单关闭通知（用于播放关闭淡出动画）
    // Menu-closing notification (used to trigger the close fade-out animation)
    void NotifyClosing() { m_controller.NotifyClosing(); }
    // 查询是否正在播放关闭淡出动画
    // Query whether the close fade-out animation is active
    bool IsClosing() const noexcept { return m_controller.IsClosing(); }

    ui::UiController& Controller() noexcept { return m_controller; }

private:
    OverlayRenderer() = default;
    // 进程直接退出时跳过 Release()，避免在加载器锁内释放渲染资源
    // Skip Release() during process termination to avoid releasing render resources under the loader lock
    ~OverlayRenderer() { if (!IsProcessTerminating()) Release(); }

    // 内部 UI 控制器实例
    // Internal UI controller instance
    ui::UiController m_controller;
};

} // namespace cmm
