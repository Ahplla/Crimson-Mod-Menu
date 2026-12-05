// 宿主托管的多模组安全 Hook 引擎：基于 MinHook 与 W^X 原子跳板链，支持内联/虚表槽/导出函数/RTTI/扫描一体化安装、多模组链式共存、动态优先级、批量操作与随模组启停联动
// Host-managed multi-mod safe hook engine: built on MinHook and W^X atomic relay chains, supporting inline/vtable/export/RTTI/scan-and-hook, multi-mod chaining, dynamic priorities, batch controls, and mod-enable sync
#pragma once

#include "crimson_mod_menu_api.h"

#include <cstdint>
#include <string>

namespace cmm::hook {

// 托管 Hook 管理器单例
// Managed hook manager singleton
class ManagedHookManager {
public:
    // 获取全局单例实例
    // Obtain the global singleton instance
    static ManagedHookManager& Instance();

    // 安装单个托管 Hook（支持内联与虚表槽，多模组同一目标自动链式串联），成功返回非零句柄
    // Install a single managed hook (inline or vtable slot, auto-chained across mods on the same target); returns non-zero handle on success
    CrimsonHookHandle Install(const char* mod_id, const CrimsonHookRequest* request);

    // 事务性批量安装多个托管 Hook：任意一项失败时自动回滚本批已安装的所有 Hook
    // Transactionally install multiple managed hooks: rolls back the entire batch if any entry fails
    bool InstallBatch(const char* mod_id, const CrimsonHookRequest* requests,
                      std::uint32_t count, CrimsonHookHandle* out_handles);

    // 按模块名与导出符号名安装托管 Hook（自动解析 GetProcAddress 并纳入多模组链）
    // Install a managed hook by module name and exported symbol name (resolves GetProcAddress into the multi-mod chain)
    CrimsonHookHandle InstallExport(const char* mod_id,
                                    const char* module_name_utf8,
                                    const char* proc_name_utf8,
                                    const CrimsonHookRequest* request);

    // 按 MSVC x64 RTTI 类名与槽位直接安装虚表槽 Hook（扫描失败或不唯一时 fail closed）
    // Install a vtable slot hook directly via MSVC x64 RTTI class lookup (fails closed on missing or ambiguous matches)
    CrimsonHookHandle InstallRttiVtable(const char* mod_id,
                                        const CrimsonRttiVtableRequest* rtti_request,
                                        const CrimsonHookRequest* hook_request,
                                        CrimsonRttiVtableResult* out_rtti_result);

    // 扫描并安装 Hook（先按扫描请求定位目标，再安全安装多模组链式 Hook，任意失败均 fail closed）
    // Scan and install a hook in one fail-closed operation (locates target via scanner, then installs a multi-mod chained hook)
    CrimsonHookHandle ScanAndInstall(const char* mod_id,
                                     const CrimsonScanRequest* scan_request,
                                     const CrimsonHookRequest* hook_request,
                                     CrimsonScanResult* out_scan_result);

    // 启用指定模组拥有的 Hook
    // Enable a hook owned by the specified mod
    bool Enable(const char* mod_id, CrimsonHookHandle handle);

    // 禁用指定模组拥有的 Hook（保留链节点与跳板，在途调用可安全返回原函数）
    // Disable a hook owned by the specified mod (keeps chain node and relay so in-flight calls return safely)
    bool Disable(const char* mod_id, CrimsonHookHandle handle);

    // 批量启用或禁用指定模组的一组 Hook（handles 为 NULL 且 count 为 0 时作用于该模组全部 Hook）
    // Batch-enable or batch-disable a mod's hooks (when handles is NULL and count is 0, applies to all hooks owned by the mod)
    bool SetBatchEnabled(const char* mod_id, const CrimsonHookHandle* handles,
                         std::uint32_t count, bool enabled);

    // 运行时调整 Hook 在多模组链中的优先级并原子重排执行顺序
    // Dynamically update a hook's priority in the multi-mod chain and atomically relink execution order
    bool SetPriority(const char* mod_id, CrimsonHookHandle handle, std::int32_t new_priority);

    // 移除指定模组拥有的 Hook；若为该目标最后一个 Hook，自动卸载底层 MinHook 或恢复虚表槽
    // Remove a hook owned by the specified mod; removes the underlying MinHook or restores the vtable slot when it is the last hook on that target
    bool Remove(const char* mod_id, CrimsonHookHandle handle);

    // 安装同进程消息或现有低级输入 Hook；返回宿主管理的不透明句柄。
    // Install same-process message or existing low-level input hooks and return an opaque managed handle.
    void* InstallWindowsHook(const char* mod_id, std::int32_t hook_id,
                             void* callback, std::uint32_t thread_id);

    // 移除 Windows Hook；失败保留所有权，成功后模块引用保留至模组注销。
    // Remove a Windows hook, retaining ownership on failure and its module reference until unregister on success.
    bool RemoveWindowsHook(const char* mod_id, void* handle);

    // 调用方排空回调并注销模组后，在注册表锁外释放手动移除 Hook 的模块引用。
    // After caller-side draining and unregister, release manually removed hook modules outside registry locks.
    void ReleaseRetiredWindowsHooks(const std::string& mod_id);

    // 查询 Hook 诊断与链状态信息
    // Query diagnostic and chain state information for a hook
    bool GetInfo(CrimsonHookHandle handle, CrimsonHookInfo* out_info);

    // 枚举挂钩在同一目标地址上的全部托管 Hook（用于冲突诊断与链审查）
    // Enumerate all managed hooks attached to the same target address (for conflict diagnostics and chain inspection)
    bool ListTargetHooks(void* target, bool is_vtable_slot,
                         CrimsonHookInfo* out_infos, std::uint32_t max_count,
                         std::uint32_t* out_total_count);

    // 解码目标地址入口已存在的外部跳转/Detour 信息
    // Decode any pre-existing external jump or detour at a target address
    bool InspectTargetDetour(const void* target, CrimsonDetourInfo* out_info);

    // 枚举指定模组（mod_id 为 NULL 时枚举进程内全部模组）的托管 Hook 列表
    // Enumerate managed hooks owned by one mod (or all mods in the process when mod_id is NULL)
    bool ListModHooks(const char* mod_id, CrimsonHookInfo* out_infos,
                      std::uint32_t max_count, std::uint32_t* out_total_count);

    // 查询全局托管 Hook 与多重 Hook 链诊断统计信息
    // Query global managed hook and multi-hook chain diagnostic statistics
    bool GetDiagnostics(CrimsonHookDiagnostics* out_diag);

    // 当玩家在菜单中启用或禁用模组时，同步带有 CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD 标志的 Hook 状态
    // Synchronize hooks flagged with CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD when the player toggles a mod on or off
    void SyncModEnabledState(const std::string& mod_id, bool mod_enabled);

    // 移除指定模组注册的全部托管 Hook（在 ModRegistry::UnregisterMod 中自动调用）
    // Remove all managed hooks owned by the specified mod (called automatically by ModRegistry::UnregisterMod)
    void RemoveModHooks(const std::string& mod_id);

    // 宿主关闭时恢复全部目标入口，失败返回 false；已发布跳板保留至进程退出。
    // Restore all targets at shutdown, returning false on failure; published trampolines survive until process exit.
    bool Shutdown();

private:
    ManagedHookManager() = default;
    ~ManagedHookManager();
    ManagedHookManager(const ManagedHookManager&) = delete;
    ManagedHookManager& operator=(const ManagedHookManager&) = delete;
};

} // namespace cmm::hook
