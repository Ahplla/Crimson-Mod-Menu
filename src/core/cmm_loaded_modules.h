#pragma once

#include <windows.h>

#include <cstdint>
#include <string>

// 文件用途：记录游戏进程启动时与运行中加载的 DLL、ASI 和 EXE，并维护会话模块清单
// File purpose: records DLL, ASI and EXE images loaded by the game process at startup and at runtime, maintaining a session module inventory

namespace cmm {

// 单个已加载映像的名称、完整路径、基址与映像大小
// One loaded image's name, full path, base address and image size
struct LoadedModuleInfo {
    std::wstring name;
    std::wstring path;
    std::uintptr_t base = 0;
    std::uint32_t image_size = 0;
};

// 完整路径只在固定容量内保存，避免加载器回调产生无界内存占用
// Full paths are retained only within a fixed capacity, preventing unbounded memory use in loader callbacks
struct LoadedModuleEvent {
    ULONG_PTR base = 0;
    std::uint32_t image_size = 0;
    DWORD loader_flags = 0;
    std::size_t path_length = 0;
    wchar_t path[4097]{};
};

// 建立本次会话的独立模块清单路径，启动快照随后写入并开启加载通知
// Establish this session's standalone module inventory path before writing the startup snapshot and enabling load notifications
void InitializeLoadedModuleLog(HMODULE self_module);

// 捕获游戏初始化完成时的模块库存并开始记录后续动态加载
// Capture the module inventory after game initialization and begin recording later dynamic loads
void CaptureLoadedModuleStartup();

// 返回加载通知是否正在记录动态模块事件
// Return whether load notifications are recording dynamic module events
bool IsLoadedModuleLogEnabled() noexcept;

// 停止接收加载事件并注销通知，不等待写线程
// Stop accepting load events and unregister notifications without waiting for the writer
void BeginLoadedModuleLogShutdown();

// 等待模块清单写线程退出并释放本模块资源
// Wait for the module inventory writer to exit and release this module's resources
void ShutdownLoadedModuleLog();

// 加载器通知入口：复制有界路径并排队，不调用宿主异步日志接口
// Loader notification entry: copy the bounded path and queue it without calling the host async log interface
void OnLoadedModuleNotification(std::uint32_t reason, const void* notification_data) noexcept;

// 补发写线程唤醒信号，供日志导出刷新动态记录队列
// Signal the writer so log export can refresh its dynamic record queue
void DrainLoadedModuleEvents();

// 后台循环的轻量刷新入口，兼容通知唤醒丢失但不访问通知状态
// Lightweight background refresh that covers a missed notification wake without touching notification state
void LoadedModuleBackgroundTick();

// 查询当前清单路径与尚未写盘的动态记录数量
// Query the current inventory path and number of dynamic records not yet written
std::wstring GetLoadedModuleLogPath();
std::uint64_t LoadedModuleEventCount() noexcept;

} // namespace cmm
