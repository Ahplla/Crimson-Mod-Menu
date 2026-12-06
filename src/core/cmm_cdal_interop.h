#pragma once

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

// 本文件：可选的 cdal.dll 只读探测接口（无硬依赖），用于原始字节读取与多重 Hook 冲突检测
// This file: optional read-only runtime probing for cdal.dll (no hard dependency), used for original-byte reads and multi-hook conflict inspection

namespace cmm::cdal_interop {

// 匹配 CDAL 公共 C 接口的 Hook 类型枚举（cdal_hook_kind）
// Hook kind enum matching the public CDAL C ABI (cdal_hook_kind)
enum class CdalHookKind : std::uint32_t {
    Function = 1,
    Mid = 2,
    Patch = 3
};

// 匹配 CDAL 公共 C 接口的 Hook 信息结构（cdal_hook_info）
// Hook inspection struct matching the public CDAL C ABI (cdal_hook_info)
struct CdalHookInfo {
    std::uint32_t struct_size = sizeof(CdalHookInfo);
    std::uint32_t handle = 0;
    CdalHookKind kind = CdalHookKind::Function;
    std::uintptr_t target = 0;
    const char* owner = nullptr;
    std::int32_t priority = 0;
    std::uint32_t id = 0;
    const char* name = nullptr;
    const char* foreign = nullptr;
    std::uint32_t chain_index = 0;
};

// CDAL 只读探测导出函数指针类型（通过 GetModuleHandleW 与 GetProcAddress 动态解析）
// Read-only CDAL export function pointer types (dynamically resolved via GetModuleHandleW and GetProcAddress)
using CdalHookCountFn = std::uint32_t (*)(void);
using CdalHookAtFn = std::int32_t (*)(std::uint32_t index, CdalHookInfo* out);
using CdalReadOriginalFn = std::int32_t (*)(
    std::uintptr_t target,
    void* out,
    std::size_t size,
    std::uint32_t* changed);

// 已解析的 CDAL 只读探测函数表（未加载或缺失导出时各成员为空）
// Resolved read-only CDAL inspection function table (null entries when cdal.dll is absent or exports are unavailable)
struct CdalInspectApi {
    CdalHookCountFn hook_count = nullptr;
    CdalHookAtFn hook_at = nullptr;
    CdalReadOriginalFn read_original = nullptr;

    bool HasHookInspection() const noexcept {
        return hook_count != nullptr && hook_at != nullptr;
    }

    bool HasReadOriginal() const noexcept {
        return read_original != nullptr;
    }
};

namespace detail {

// 单元测试专用覆盖指针（生产环境恒为空）
// Unit-test override pointer (always null in production)
inline std::atomic<const CdalInspectApi*>& TestOverrideSlot() noexcept {
    static std::atomic<const CdalInspectApi*> slot{nullptr};
    return slot;
}

} // namespace detail

// 仅限单元测试：注入或清除模拟的 CDAL 只读探测函数表
// Unit tests only: install or clear a mock CDAL read-only inspection function table
inline void SetCdalInspectOverrideForTests(const CdalInspectApi* api) noexcept {
    detail::TestOverrideSlot().store(api, std::memory_order_release);
}

// 动态探测当前进程是否已加载 cdal.dll 并解析其只读检测与原始字节读取导出
// Dynamically probe whether cdal.dll is loaded in this process and resolve its read-only inspection and original-byte exports
inline CdalInspectApi ProbeCdalInspect() noexcept {
    if (const CdalInspectApi* overrideApi = detail::TestOverrideSlot().load(std::memory_order_acquire)) {
        return *overrideApi;
    }
    CdalInspectApi api{};
    const HMODULE cdalModule = GetModuleHandleW(L"cdal.dll");
    if (!cdalModule) {
        return api;
    }
    api.hook_count = reinterpret_cast<CdalHookCountFn>(
        GetProcAddress(cdalModule, "cdal_hook_count"));
    api.hook_at = reinterpret_cast<CdalHookAtFn>(
        GetProcAddress(cdalModule, "cdal_hook_at"));
    api.read_original = reinterpret_cast<CdalReadOriginalFn>(
        GetProcAddress(cdalModule, "cdal_read_original"));
    return api;
}

// 查询目标地址附近（默认前 16 字节窗口）是否存在 CDAL 活动的钩子或字节补丁，并可返回首条信息
// Query whether CDAL currently has an active hook or byte patch within a target entry window (default 16 bytes) and optionally return the first match
inline std::uint32_t CountCdalHooksNearTarget(
    const CdalInspectApi& api,
    const void* target,
    std::size_t entryWindowBytes = 16,
    CdalHookInfo* outFirst = nullptr) noexcept {
    if (!api.HasHookInspection() || !target || entryWindowBytes == 0) {
        return 0;
    }
    const auto start = reinterpret_cast<std::uintptr_t>(target);
    const std::uintptr_t end = start + entryWindowBytes;
    const std::uint32_t total = api.hook_count();
    std::uint32_t matches = 0;
    for (std::uint32_t i = 0; i < total; ++i) {
        CdalHookInfo info{};
        info.struct_size = sizeof(info);
        if (api.hook_at(i, &info) != 0) {
            continue;
        }
        if (info.target >= start && info.target < end) {
            if (matches == 0 && outFirst) {
                *outFirst = info;
            }
            ++matches;
        }
    }
    return matches;
}

} // namespace cmm::cdal_interop
