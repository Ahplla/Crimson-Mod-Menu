// 抽象内存与签名扫描引擎：对齐 CrimsonRoute 扫描能力（IDA 掩码/多备选/原始字节、PE 节范围、.pdata 函数边界、RIP 相对解析、RTTI vtable 索引）
// Abstract memory and signature scanner: aligned with CrimsonRoute (IDA wildcards/alternatives/raw bytes, PE sections, .pdata function bounds, RIP-relative resolution, RTTI vtable index)
#pragma once

#include "crimson_mod_menu_api.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace cmm::scanner {

// 已验证的 PE64 映像视图（可来自已加载模块或单元测试构造的内存映像）
// Validated PE64 image view (either from a loaded module or an in-memory synthetic image for unit tests)
struct ImageView {
    const std::uint8_t* base = nullptr;
    const IMAGE_NT_HEADERS64* headers = nullptr;
    std::size_t size = 0;

    explicit operator bool() const noexcept { return base && headers && size > 0; }
};

// 已验证的函数代码区间 [begin, end)
// Validated function code range [begin, end)
struct CodeRange {
    const std::uint8_t* begin = nullptr;
    const std::uint8_t* end = nullptr;

    explicit operator bool() const noexcept { return begin && end && end > begin; }
};

// 安全检查 [pointer, pointer+size) 是否全部落在已提交且可读的页面中
// Safely verify that [pointer, pointer+size) lies entirely within committed readable pages
bool IsReadableMemory(const void* pointer, std::size_t size) noexcept;

// 检查地址是否位于已提交的可执行页面中
// Check whether an address lies in committed executable pages
bool IsExecutableMemory(const void* address) noexcept;

// 返回包含地址的已提交内存区域及访问权限，读取失败时清空输出。
// Return the committed region containing an address and its access flags, clearing output on failure.
bool QueryMemoryRegion(const void* address, CrimsonMemoryRegion* out_region) noexcept;

// 只在完整读取全部请求字节时成功。
// Succeed only when every requested byte was read.
bool ReadMemory(const void* address, void* output, std::size_t bytes) noexcept;

// 从已加载模块名解析并校验 PE64 映像头（module_name_utf8 为空或 NULL 表示主可执行映像）
// Resolve and validate a PE64 image header from a loaded module name (NULL or empty selects the main executable)
ImageView OpenModuleImage(const char* module_name_utf8) noexcept;

// 从给定内存缓冲区校验 PE64 映像头（适用于离线/单元测试映像）
// Validate a PE64 image header from a caller-provided memory buffer (for offline and unit-test images)
ImageView OpenMemoryImage(const std::uint8_t* base, std::size_t size) noexcept;

// 在映像 .pdata 异常目录中二分查找包含 address 的函数范围
// Binary-search the image .pdata exception directory for the function range containing address
CodeRange FindContainingFunction(const ImageView& image, const std::uint8_t* address) noexcept;

// 验证 address 是否为 .pdata 中的函数入口并返回其完整范围
// Verify that address is a .pdata function start and return its full range
CodeRange FunctionRangeAt(const ImageView& image, const std::uint8_t* entry) noexcept;

// 判断映像是否包含有效的 .pdata 异常目录
// Check whether the image contains a valid .pdata exception directory
bool HasExceptionDirectory(const ImageView& image) noexcept;

// 检查 [address, address+size) 是否完全落在映像可写非可执行数据节中
// Check whether [address, address+size) lies entirely inside a writable non-executable data section of the image
bool IsWritableImageDataRange(const ImageView& image, const std::uint8_t* address, std::size_t size) noexcept;

// 检查 address 是否位于映像可执行节中
// Check whether address lies inside an executable section of the image
bool IsExecutableImageAddress(const ImageView& image, const void* address) noexcept;

// 解析 RIP 相对指令的目标地址（溢出安全）
// Resolve the target address of a RIP-relative instruction (overflow-safe)
const std::uint8_t* ResolveRipRelative(const std::uint8_t* instruction,
                                       std::size_t disp_offset,
                                       std::size_t instruction_size) noexcept;

// 沿相对跳转/调用指令（如 0xE8 CALL、0xE9 JMP）解析目标地址
// Follow a relative branch or call instruction (e.g., 0xE8 CALL, 0xE9 JMP) to its target address
const std::uint8_t* FollowRelativeBranch(const std::uint8_t* instruction, std::uint8_t opcode) noexcept;

// 检查从 function_start 开始的函数内是否存在指向 callee 的直接 CALL (0xE8)
// Check whether the function starting at function_start contains a direct CALL (0xE8) to callee
bool CallsFunction(const ImageView& image, const std::uint8_t* function_start, const std::uint8_t* callee) noexcept;

// 在指定 PE64 映像的可执行节中执行唯一 IDA 签名扫描（支持 "??" / "C?" 通配符与 "|" 多备选）
// Find a unique IDA signature across executable sections of a PE64 image (supports "??" / "C?" wildcards and "|" alternatives)
const std::uint8_t* FindUniqueCodePattern(const ImageView& image,
                                          std::string_view alternatives,
                                          std::uint32_t* out_match_count = nullptr) noexcept;

// 查询模块 PE 信息（C API 后端）
// Query PE module information (C API backend)
bool QueryModuleInfo(const char* module_name_utf8, CrimsonModuleInfo* out_info);

// 枚举已加载模块自己的导入槽，回调返回零时停止；所有字符串只在回调期间借用。
// Visit a loaded module's own import slots, stopping when the callback returns zero; strings are borrowed during the callback.
bool VisitImports(const char* module_name_utf8, CrimsonImportVisitFn visitor, void* context);

// 执行抽象模式扫描请求（C API 后端）
// Execute an abstract pattern scan request (C API backend)
bool ScanPattern(const CrimsonScanRequest* request, CrimsonScanResult* out_result);

// 执行指令/地址/函数边界解析请求（C API 后端）
// Execute an instruction, address, or function-boundary resolution request (C API backend)
bool ResolveAddress(const CrimsonScanResolveRequest* request, CrimsonScanResolveResult* out_result);

// 执行 MSVC x64 RTTI vtable 查找请求（C API 后端）
// Execute an MSVC x64 RTTI vtable lookup request (C API backend)
bool FindRttiVtable(const CrimsonRttiVtableRequest* request, CrimsonRttiVtableResult* out_result);

// 离线映像与运行时共用完全相同的扫描、地址解析和 RTTI 实现。
// Offline images use exactly the same scanning, address resolution, and RTTI implementation as runtime.
bool ScanPattern(const ImageView& image, const CrimsonScanRequest* request, CrimsonScanResult* out_result);
bool ResolveAddress(const ImageView& image, const CrimsonScanResolveRequest* request, CrimsonScanResolveResult* out_result);
bool FindRttiVtable(const ImageView& image, const CrimsonRttiVtableRequest* request, CrimsonRttiVtableResult* out_result);
bool InspectDetour(const void* entry, CrimsonDetourInfo* out_info);

// 清理缓存的 RTTI 索引（测试或关闭时调用）
// Clear cached RTTI indices (called during tests or shutdown)
void ResetScannerCaches();

} // namespace cmm::scanner
