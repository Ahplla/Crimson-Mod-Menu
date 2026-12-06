// 宿主托管的模组日志服务：按模组隔离目录、默认与宿主一致的格式与 5 份轮转保留、后台异步写盘
// Host-managed mod logging service: per-mod directories, host-identical format and 5-file retention by default, async background writes
#pragma once

#include "crimson_mod_menu_api.h"

#include <cstdint>
#include <string>

namespace cmm {

// 托管模组日志存储单例：负责目录创建、日志轮转、异步写盘与卸载清理
// Managed mod log store singleton: owns directory creation, rotation/pruning, async writes, and unload cleanup
class ModLogStore {
public:
    // 获取全局单例实例
    // Obtain the global singleton instance
    static ModLogStore& Instance();

    // 默认单模组保留日志文件数（与宿主一致）
    // Default number of retained log files per mod (matches the host)
    static constexpr std::uint32_t kDefaultMaxFiles = 5;
    // 允许配置的最大单模组保留日志文件数
    // Maximum configurable retained log files per mod
    static constexpr std::uint32_t kMaxAllowedFiles = 100;

    // 供单元测试覆写托管日志根目录；空串恢复为宿主默认数据目录
    // Override the managed log root directory for unit tests; empty string restores the default host data directory
    void SetDirectory(const std::wstring& root_dir);

    // 配置指定模组的托管日志参数（保留数量、最低等级、标志位）；未配置时首次写日志自动使用默认参数
    // Configure managed log parameters for a mod (retention count, minimum level, flags); first log call auto-initializes defaults if unconfigured
    bool Configure(const char* mod_id, const CrimsonModLogConfig* config);

    // 写入一条模组日志（非阻塞入队，后台线程按宿主格式落盘）
    // Write a mod log entry (non-blocking enqueue, flushed by background worker in host format)
    bool Log(const char* mod_id, CrimsonLogLevel level, const char* category_utf8, const char* message_utf8);

    // 同步刷盘指定模组当前已入队的日志条目
    // Synchronously flush all currently queued log entries for the given mod
    bool Flush(const char* mod_id);

    // 同步刷盘全部活动模组的托管日志，供支持日志导出前调用
    // Synchronously flush all active managed mod logs, used before support-log export
    void FlushAll();

    // 拷贝指定模组当前活动日志文件的 UTF-8 路径；返回含结尾零所需字节数，失败返回 0
    // Copy the active log file path of the given mod in UTF-8; returns required bytes including NUL, or 0 on failure
    std::uint32_t CopyLogPath(const char* mod_id, char* out_path_utf8, std::uint32_t capacity);

    // 后台查询当前或历史日志；尾部读取最多 8 MiB，不隐式创建文件。
    // Query current or historical logs on a worker; tail reads are bounded to 8 MiB and never create files.
    int Read(const char* mod_id, const char* file_name, std::uint32_t maximum, char* output,
             std::uint32_t capacity, std::uint32_t* bytes, std::uint64_t* revision);
    // 最新日志优先，回调只接收文件名，无法访问其它模组文件。
    // Visit newest logs first; callbacks receive names and cannot access other mods' files.
    int Visit(const char* mod_id, CrimsonModLogVisitFn visitor, void* context);

    // 注销模组时刷盘并关闭其日志句柄
    // Flush and close the mod's log handle when the mod unregisters
    void CloseMod(const std::string& mod_id);

    // 宿主关闭时刷盘全部模组日志并停止后台写线程
    // Flush all mod logs and stop the background writer thread during host shutdown
    void Shutdown();

#ifdef CMM_UNIT_TESTS
    // 测试专用：暂停写线程以验证生产者不等待磁盘操作。
    // Tests only: pause the writer to verify producers never wait for disk operations.
    void SetWriteBarrierForTesting(void* entered, void* resume);
#endif

private:
    ModLogStore() = default;
    ~ModLogStore();
    ModLogStore(const ModLogStore&) = delete;
    ModLogStore& operator=(const ModLogStore&) = delete;
};

} // namespace cmm
