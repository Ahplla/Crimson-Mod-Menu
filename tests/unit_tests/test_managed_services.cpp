// 单元测试：验证托管模组日志、抽象内存/签名扫描引擎与多模组安全 Hook 链
// Unit tests: verify host-managed mod logging, abstract memory/signature scanner, and multi-mod safe hook chains
#include "test_api_access.h"
#include "crimson_mod_menu.hpp"
#include "core/cmm_cdal_interop.h"
#include "core/cmm_mod_log.h"
#include "core/cmm_memory_scanner.h"
#include "overlay/hook/cmm_managed_hooks.h"
#include "mod_discovery/cmm_registry.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#define SVC_CHECK(x) do { if (!(x)) { std::printf("[FAIL] ManagedServices:%d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {

// 供内联多模组 Hook 测试使用的独立目标函数（禁止内联与 ICF 折叠）
// Standalone target function for inline multi-mod hook tests (noinline, unique body to avoid ICF)
__declspec(noinline) int HookTargetAdd(int a, int b) {
    volatile int tag = 0x1357;
    return a + b + (tag - 0x1357);
}

// 供扫描并挂钩测试使用的独立非叶函数（确保 Release 优化下生成 .pdata 函数表项）
// Standalone non-leaf target function for scan-and-install-hook tests (ensures .pdata entry exists under Release /O2)
__declspec(noinline) int HookTargetMul(int a, int b) {
    volatile DWORD tid = GetCurrentThreadId();
    volatile int tag = 0x2468ACE1;
    return (a * b) ^ ((tag ^ 0x2468ACE1) & static_cast<int>(tid));
}

// 供批量事务 Hook 测试使用的第二个独立目标函数
// Second standalone target function for transactional batch hook tests
__declspec(noinline) int HookTargetSub(int a, int b) {
    volatile int tag = 0x55AA1234;
    return (a - b) + (tag - 0x55AA1234);
}

// 供多模组链顺序验证记录调用轨迹
// Call trace log for verifying multi-mod chain execution order
std::string g_chainTrace;

using AddFn = int (*)(int, int);
AddFn g_origAddA = nullptr;
AddFn g_origAddB = nullptr;
AddFn g_origAddC = nullptr;

int DetourAddA(int a, int b) {
    g_chainTrace += "A";
    return g_origAddA(a, b) + 10;
}

int DetourAddB(int a, int b) {
    g_chainTrace += "B";
    return g_origAddB(a, b) + 100;
}

int DetourAddC(int a, int b) {
    g_chainTrace += "C";
    return g_origAddC(a, b) + 1000;
}

using MulFn = int (*)(int, int);
MulFn g_origMul = nullptr;
int DetourMul(int a, int b) {
    return g_origMul(a, b) + 7;
}

using SubFn = int (*)(int, int);
SubFn g_origSub = nullptr;
int DetourSub(int a, int b) {
    return g_origSub(a, b) + 3;
}

// 供 RTTI vtable 查找与多模组虚表槽挂钩测试使用的多态类
// Polymorphic class used to verify MSVC x64 RTTI vtable lookup and multi-mod vtable slot hooking
class CmmScannerRttiFixture {
public:
    virtual ~CmmScannerRttiFixture() = default;
    __declspec(noinline) virtual int Compute(int x) {
        volatile int k = 0x4142;
        return x * 2 + (k - 0x4142);
    }
};

using ComputeFn = int (*)(CmmScannerRttiFixture*, int);
ComputeFn g_origCompute1 = nullptr;
ComputeFn g_origCompute2 = nullptr;

int DetourCompute1(CmmScannerRttiFixture* self, int x) {
    return g_origCompute1(self, x) + 1;
}

int DetourCompute2(CmmScannerRttiFixture* self, int x) {
    return g_origCompute2(self, x) + 5;
}

std::string ReadWholeFile(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

int TestManagedModLogging(const CrimsonModMenuApiV1& api) {
    namespace fs = std::filesystem;
    const fs::path testRoot = fs::current_path() / "test-output" / "managed_mod_logs";
    std::error_code ec;
    fs::remove_all(testRoot, ec);
    cmm::ModLogStore::Instance().SetDirectory(testRoot.wstring());

    // 1. 无需提前配置即可直接写日志（默认保留 5 份、宿主格式）
    // 1. Logging works immediately without prior configuration (default 5-file retention, host format)
    SVC_CHECK(api.log_mod_message("mod_log_alpha", CRIMSON_LOG_INFO, nullptr, "hello default") == 1);
    SVC_CHECK(api.log_mod_message("mod_log_alpha", CRIMSON_LOG_WARN, "net", "retrying\nline2") == 1);
    SVC_CHECK(api.flush_mod_log("mod_log_alpha") == 1);

    char pathBuf[512]{};
    const uint32_t needed = api.copy_mod_log_path("mod_log_alpha", pathBuf, sizeof(pathBuf));
    SVC_CHECK(needed > 1 && needed <= sizeof(pathBuf));
    const fs::path logPath(reinterpret_cast<const char8_t*>(pathBuf));
    SVC_CHECK(fs::exists(logPath));

    const std::string content = ReadWholeFile(logPath);
    SVC_CHECK(content.find("] [INFO] hello default\r\n") != std::string::npos);
    SVC_CHECK(content.find("] [WARN] [net] retrying\\nline2\r\n") != std::string::npos);

    // 2. 自定义保留数量（max_files = 2）并验证旧文件自动裁剪
    // 2. Custom retention count (max_files = 2) prunes excess older files
    const fs::path modDir = testRoot / "mod_log_beta";
    fs::create_directories(modDir, ec);
    for (int i = 1; i <= 4; ++i) {
        std::ofstream f(modDir / ("mod_log_beta-2026010" + std::to_string(i) + "-000000-000.log"));
        f << "old " << i << "\n";
    }
    CrimsonModLogConfig cfg{sizeof(cfg), 2, CRIMSON_LOG_WARN, CRIMSON_MOD_LOG_FLUSH_IMMEDIATELY};
    SVC_CHECK(api.configure_mod_log("mod_log_beta", &cfg) == 1);
    // INFO 低于 min_level(WARN) 应被过滤
    // INFO below min_level (WARN) should be filtered out
    SVC_CHECK(api.log_mod_message("mod_log_beta", CRIMSON_LOG_INFO, nullptr, "filtered") == 1);
    SVC_CHECK(api.log_mod_message("mod_log_beta", CRIMSON_LOG_ERROR, "core", "kept error") == 1);
    SVC_CHECK(api.flush_mod_log("mod_log_beta") == 1);

    std::size_t fileCount = 0;
    for (const auto& entry : fs::directory_iterator(modDir)) {
        if (entry.is_regular_file()) ++fileCount;
    }
    SVC_CHECK(fileCount == 2);

    char betaPath[512]{};
    SVC_CHECK(api.copy_mod_log_path("mod_log_beta", betaPath, sizeof(betaPath)) > 1);
    const std::string betaText = ReadWholeFile(fs::path(reinterpret_cast<const char8_t*>(betaPath)));
    SVC_CHECK(betaText.find("filtered") == std::string::npos);
    SVC_CHECK(betaText.find("] [ERROR] [core] kept error\r\n") != std::string::npos);

    // 3. 清理并恢复默认目录
    // 3. Clean up and restore default directory
    cmm::ModLogStore::Instance().CloseMod("mod_log_alpha");
    cmm::ModLogStore::Instance().CloseMod("mod_log_beta");
    cmm::ModLogStore::Instance().SetDirectory(L"");
    fs::remove_all(testRoot, ec);
    return 0;
}

int TestAbstractMemoryScanner(const CrimsonModMenuApiV1& api) {
    // 1. 查询主模块信息
    // 1. Query main executable module info
    CrimsonModuleInfo modInfo{};
    modInfo.struct_size = sizeof(modInfo);
    SVC_CHECK(api.scan_module_info(nullptr, &modInfo) == 1);
    SVC_CHECK(modInfo.base_address != nullptr && modInfo.image_size > 0 && modInfo.section_count > 0);

    // 2. IDA 模式扫描（含通配符与 | 多备选）与原始字节+掩码扫描
    // 2. IDA pattern scan (wildcards & | alternatives) and raw bytes+mask scan
    const std::uint8_t sampleBuf[] = {
        0x90, 0x48, 0x8B, 0xC1, 0xE8, 0x11, 0x22, 0x33, 0x44, 0xC3,
        0x90, 0x48, 0x8B, 0xC1, 0xE8, 0x55, 0x66, 0x77, 0x88, 0xC3
    };
    CrimsonScanRequest req{};
    req.struct_size = sizeof(req);
    req.scope = CRIMSON_SCAN_SCOPE_ADDRESS_RANGE;
    req.range_start = sampleBuf;
    req.range_end = sampleBuf + sizeof(sampleBuf);
    req.pattern_ida = "AA BB CC | 48 8B C? E8 11 ?? 33 44 C3";
    req.flags = CRIMSON_SCAN_REQUIRE_UNIQUE;

    CrimsonScanResult res{};
    res.struct_size = sizeof(res);
    SVC_CHECK(api.scan_pattern(&req, &res) == 1);
    SVC_CHECK(res.status == CRIMSON_SCAN_STATUS_OK && res.total_matches == 1);
    SVC_CHECK(res.match_address == const_cast<std::uint8_t*>(sampleBuf + 1));

    // 重复命中且要求唯一时必须 fail closed
    // Duplicate match with REQUIRE_UNIQUE must fail closed
    req.pattern_ida = "48 8B C? E8 ?? ?? ?? ?? C3";
    SVC_CHECK(api.scan_pattern(&req, &res) == 0);
    SVC_CHECK(res.status == CRIMSON_SCAN_STATUS_NOT_UNIQUE && res.total_matches == 2);

    // 原始字节+掩码扫描收集全部命中
    // Raw bytes+mask scan collecting all hits
    const std::uint8_t rawBytes[] = {0x48, 0x8B, 0xC0, 0xE8};
    const std::uint8_t rawMask[]  = {0xFF, 0xFF, 0xF0, 0xFF};
    void* hits[4]{};
    req.pattern_ida = nullptr;
    req.pattern_bytes = rawBytes;
    req.pattern_mask = rawMask;
    req.pattern_length = sizeof(rawBytes);
    req.flags = CRIMSON_SCAN_DEFAULT;
    res.out_matches = hits;
    res.max_matches = 4;
    SVC_CHECK(api.scan_pattern(&req, &res) == 1);
    SVC_CHECK(res.total_matches == 2 && res.returned_matches == 2);
    SVC_CHECK(hits[0] == const_cast<std::uint8_t*>(sampleBuf + 1));
    SVC_CHECK(hits[1] == const_cast<std::uint8_t*>(sampleBuf + 11));

    // 3. 解析 .pdata 函数边界与 RIP 相对地址
    // 3. Resolve .pdata function bounds and RIP-relative addresses
    CrimsonScanResolveRequest rreq{};
    rreq.struct_size = sizeof(rreq);
    rreq.kind = CRIMSON_RESOLVE_CONTAINING_FUNCTION;
    rreq.address = reinterpret_cast<const std::uint8_t*>(&HookTargetMul) + 4;
    CrimsonScanResolveResult rres{};
    rres.struct_size = sizeof(rres);
    SVC_CHECK(api.scan_resolve(&rreq, &rres) == 1);
    SVC_CHECK(rres.resolved_address == reinterpret_cast<void*>(&HookTargetMul));
    SVC_CHECK(rres.range_end > rres.resolved_address);

    // RIP 相对解析：48 8B 05 <disp32=0x10> => next + 0x10 = buf + 7 + 0x10
    // RIP-relative resolution: 48 8B 05 <disp32=0x10> => next + 0x10 = buf + 7 + 0x10
    const std::uint8_t ripInsn[] = {0x48, 0x8B, 0x05, 0x10, 0x00, 0x00, 0x00};
    rreq = {};
    rreq.struct_size = sizeof(rreq);
    rreq.kind = CRIMSON_RESOLVE_RIP_RELATIVE;
    rreq.address = ripInsn;
    rreq.disp_offset = 3;
    rreq.instruction_size = 7;
    SVC_CHECK(api.scan_resolve(&rreq, &rres) == 1);
    SVC_CHECK(rres.resolved_address == const_cast<std::uint8_t*>(ripInsn + 7 + 0x10));

    // 4. MSVC x64 RTTI vtable 查找
    // 4. MSVC x64 RTTI vtable lookup
    CmmScannerRttiFixture fixture;
    void** fixtureVtable = *reinterpret_cast<void***>(&fixture);
    CrimsonRttiVtableRequest vreq{};
    vreq.struct_size = sizeof(vreq);
    vreq.decorated_name = typeid(CmmScannerRttiFixture).raw_name();
    vreq.slot_index = 1;
    CrimsonRttiVtableResult vres{};
    vres.struct_size = sizeof(vres);
    SVC_CHECK(api.scan_rtti_vtable(&vreq, &vres) == 1);
    SVC_CHECK(vres.vtable_matches == 1 && vres.vtable_address == fixtureVtable);
    SVC_CHECK(vres.slot_count >= 2 && vres.slot_address == &fixtureVtable[1] && vres.slot_function == fixtureVtable[1]);

    return 0;
}

int TestMultiModManagedHooks(const CrimsonModMenuApiV1& api) {
    // 1. 同一目标函数上的三模组链式 Hook + 优先级排序 + 动态调整优先级 + 任意顺序卸载
    // 1. Three-mod chained hooks on the same target + priority ordering + dynamic reprioritize + arbitrary removal
    SVC_CHECK(HookTargetAdd(2, 3) == 5);

    CrimsonHookRequest reqA{sizeof(reqA), "add_a", reinterpret_cast<void*>(&HookTargetAdd),
                            reinterpret_cast<void*>(&DetourAddA), reinterpret_cast<void**>(&g_origAddA),
                            10, CRIMSON_HOOK_DEFAULT};
    CrimsonHookRequest reqB{sizeof(reqB), "add_b", reinterpret_cast<void*>(&HookTargetAdd),
                            reinterpret_cast<void*>(&DetourAddB), reinterpret_cast<void**>(&g_origAddB),
                            20, CRIMSON_HOOK_DEFAULT};
    CrimsonHookRequest reqC{sizeof(reqC), "add_c", reinterpret_cast<void*>(&HookTargetAdd),
                            reinterpret_cast<void*>(&DetourAddC), reinterpret_cast<void**>(&g_origAddC),
                            5, CRIMSON_HOOK_DEFAULT};

    const CrimsonHookHandle hA = api.install_hook("mod_hook_a", &reqA);
    const CrimsonHookHandle hB = api.install_hook("mod_hook_b", &reqB);
    const CrimsonHookHandle hC = api.install_hook("mod_hook_c", &reqC);
    SVC_CHECK(hA != 0 && hB != 0 && hC != 0);

    // 预期执行顺序：B(20) -> A(10) -> C(5) -> Original
    // Expected order: B(20) -> A(10) -> C(5) -> Original
    g_chainTrace.clear();
    SVC_CHECK(HookTargetAdd(2, 3) == 5 + 10 + 100 + 1000);
    SVC_CHECK(g_chainTrace == "BAC");

    // 诊断枚举目标链上的全部 Hook
    // Enumerate all hooks on the target chain for diagnostics
    CrimsonHookInfo infos[4]{};
    for (auto& info : infos) info.struct_size = sizeof(info);
    uint32_t total = 0;
    SVC_CHECK(api.list_target_hooks(reinterpret_cast<void*>(&HookTargetAdd), 0, infos, 4, &total) == 1);
    SVC_CHECK(total == 3 && std::strcmp(infos[0].owner_mod_id, "mod_hook_b") == 0);
    SVC_CHECK(std::strcmp(infos[1].owner_mod_id, "mod_hook_a") == 0);
    SVC_CHECK(std::strcmp(infos[2].owner_mod_id, "mod_hook_c") == 0);

    // 验证全局多重 Hook 诊断与按模组/全进程枚举
    // Verify global multi-hook diagnostics and per-mod / process-wide enumeration
    CrimsonHookDiagnostics diag{};
    diag.struct_size = sizeof(diag);
    SVC_CHECK(api.get_hook_diagnostics(&diag) == 1);
    SVC_CHECK(diag.total_hooks == 3 && diag.enabled_hooks == 3 && diag.shared_targets == 1 && diag.max_chain_depth == 3);
    uint32_t modTotal = 0;
    SVC_CHECK(api.list_mod_hooks("mod_hook_a", infos, 4, &modTotal) == 1 && modTotal == 1);
    uint32_t allTotal = 0;
    SVC_CHECK(api.list_mod_hooks(nullptr, infos, 4, &allTotal) == 1 && allTotal == 3);

    // 动态提高 C 的优先级至 30 -> 预期顺序 C -> B -> A
    // Dynamically raise C's priority to 30 -> expected order C -> B -> A
    SVC_CHECK(api.set_hook_priority("mod_hook_c", hC, 30) == 1);
    g_chainTrace.clear();
    SVC_CHECK(HookTargetAdd(2, 3) == 5 + 10 + 100 + 1000);
    SVC_CHECK(g_chainTrace == "CBA");

    // 禁用中间节点 B -> 预期顺序 C -> A
    // Disable middle node B -> expected order C -> A
    SVC_CHECK(api.disable_hook("mod_hook_b", hB) == 1);
    g_chainTrace.clear();
    SVC_CHECK(HookTargetAdd(2, 3) == 5 + 10 + 1000);
    SVC_CHECK(g_chainTrace == "CA");

    // 移除最外层节点 C -> A 继续无损运行
    // Remove outermost node C -> A continues working cleanly
    SVC_CHECK(api.remove_hook("mod_hook_c", hC) == 1);
    g_chainTrace.clear();
    SVC_CHECK(HookTargetAdd(2, 3) == 5 + 10);
    SVC_CHECK(g_chainTrace == "A");

    // 移除剩余节点 -> 原函数完全恢复
    // Remove remaining nodes -> original function fully restored
    SVC_CHECK(api.remove_hook("mod_hook_a", hA) == 1);
    SVC_CHECK(api.remove_hook("mod_hook_b", hB) == 1);
    g_chainTrace.clear();
    SVC_CHECK(HookTargetAdd(2, 3) == 5);
    SVC_CHECK(g_chainTrace.empty());

    // 2. 事务性批量安装回滚测试（第二项非法时第一项自动回滚）
    // 2. Transactional batch rollback test (invalid second entry rolls back the first)
    CrimsonHookRequest batch[2]{};
    batch[0] = {sizeof(batch[0]), "sub_ok", reinterpret_cast<void*>(&HookTargetSub),
                reinterpret_cast<void*>(&DetourSub), reinterpret_cast<void**>(&g_origSub),
                0, CRIMSON_HOOK_DEFAULT};
    batch[1] = {sizeof(batch[1]), "bad_null", nullptr, nullptr, nullptr, 0, CRIMSON_HOOK_DEFAULT};
    CrimsonHookHandle batchHandles[2]{};
    SVC_CHECK(api.install_hooks("mod_batch", batch, 2, batchHandles) == 0);
    SVC_CHECK(batchHandles[0] == 0 && batchHandles[1] == 0);
    SVC_CHECK(HookTargetSub(10, 4) == 6);

    // 3. 扫描并安装一体化 Hook（通过特征扫描定位 HookTargetMul 的立即数并回溯 .pdata 函数入口）
    // 3. Scan-and-install hook (find HookTargetMul's immediate constant and resolve .pdata function entry)
    CrimsonScanRequest sreq{};
    sreq.struct_size = sizeof(sreq);
    sreq.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    sreq.pattern_ida = "E1 AC 68 24";
    sreq.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | CRIMSON_SCAN_CONTAINING_FUNCTION;
    CrimsonHookRequest hreq{sizeof(hreq), "mul_scanned", nullptr,
                            reinterpret_cast<void*>(&DetourMul), reinterpret_cast<void**>(&g_origMul),
                            0, CRIMSON_HOOK_DEFAULT};
    CrimsonScanResult sres{};
    sres.struct_size = sizeof(sres);
    const CrimsonHookHandle hMul = api.scan_and_install_hook("mod_scan_hook", &sreq, &hreq, &sres);
    SVC_CHECK(hMul != 0 && sres.match_address == reinterpret_cast<void*>(&HookTargetMul));
    SVC_CHECK(HookTargetMul(3, 4) == 12 + 7);

    // 解码当前目标入口跳板
    // Inspect detour installed at target entry
    CrimsonDetourInfo dinfo{};
    dinfo.struct_size = sizeof(dinfo);
    SVC_CHECK(api.inspect_target_detour(reinterpret_cast<const void*>(&HookTargetMul), &dinfo) == 1);
    SVC_CHECK(dinfo.has_detour == 1 && dinfo.destination != nullptr);

    SVC_CHECK(api.remove_mod_hooks("mod_scan_hook") == 1);
    SVC_CHECK(HookTargetMul(3, 4) == 12);

    // 4. RTTI vtable 多模组虚表槽挂钩（通过 volatile 指针强制虚表分发，避免 /O2 去虚化）
    // 4. Multi-mod RTTI vtable slot hooking (call via volatile pointer so /O2 does not devirtualize)
    CmmScannerRttiFixture obj;
    CmmScannerRttiFixture* volatile vptr = &obj;
    SVC_CHECK(vptr->Compute(5) == 10);
    CrimsonRttiVtableRequest rvReq{sizeof(rvReq), nullptr, typeid(CmmScannerRttiFixture).raw_name(), 1, nullptr};
    CrimsonHookRequest vhReq1{sizeof(vhReq1), "vtable_1", nullptr,
                              reinterpret_cast<void*>(&DetourCompute1), reinterpret_cast<void**>(&g_origCompute1),
                              10, CRIMSON_HOOK_VTABLE_SLOT};
    CrimsonHookRequest vhReq2{sizeof(vhReq2), "vtable_2", nullptr,
                              reinterpret_cast<void*>(&DetourCompute2), reinterpret_cast<void**>(&g_origCompute2),
                              20, CRIMSON_HOOK_VTABLE_SLOT};
    const CrimsonHookHandle hV1 = api.install_rtti_vtable_hook("mod_vt_1", &rvReq, &vhReq1, nullptr);
    const CrimsonHookHandle hV2 = api.install_rtti_vtable_hook("mod_vt_2", &rvReq, &vhReq2, nullptr);
    SVC_CHECK(hV1 != 0 && hV2 != 0);
    SVC_CHECK(vptr->Compute(5) == 10 + 1 + 5);
    SVC_CHECK(api.remove_hook("mod_vt_1", hV1) == 1);
    SVC_CHECK(vptr->Compute(5) == 10 + 5);
    SVC_CHECK(api.remove_hook("mod_vt_2", hV2) == 1);
    SVC_CHECK(vptr->Compute(5) == 10);

    // 5. 注销模组自动清理其全部托管 Hook
    // 5. Unregistering a mod automatically cleans up all its managed hooks
    CrimsonModRegistration reg{};
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "mod_auto_clean";
    SVC_CHECK(api.register_mod(&reg) == 1);
    CrimsonHookRequest cleanReq{sizeof(cleanReq), "auto_clean", reinterpret_cast<void*>(&HookTargetSub),
                                reinterpret_cast<void*>(&DetourSub), reinterpret_cast<void**>(&g_origSub),
                                0, CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD};
    SVC_CHECK(api.install_hook("mod_auto_clean", &cleanReq) != 0);
    SVC_CHECK(HookTargetSub(10, 4) == 9);
    // 禁用模组时带 AUTO_DISABLE_WITH_MOD 的 Hook 自动暂停，重新启用后恢复
    // Hook with AUTO_DISABLE_WITH_MOD pauses when the mod is disabled and resumes when re-enabled
    cmm::ModRegistry::Instance().SetModEnabled("mod_auto_clean", false);
    SVC_CHECK(HookTargetSub(10, 4) == 6);
    cmm::ModRegistry::Instance().SetModEnabled("mod_auto_clean", true);
    SVC_CHECK(HookTargetSub(10, 4) == 9);
    // 注销模组自动卸载 Hook
    // Unregistering the mod removes the hook automatically
    SVC_CHECK(api.unregister_mod("mod_auto_clean") == 1);
    SVC_CHECK(HookTargetSub(10, 4) == 6);

    return 0;
}

// 模拟 CDAL 只读探测接口用于验证冲突检测、原始字节扫描以及本宿主独立安装 Hook 与直通卸载保护
// Mock read-only CDAL inspection API for verifying conflict detection, original-byte scanning, host-owned hook installation, and pass-through teardown protection
struct MockCdalInspectState {
    std::uintptr_t reportedTarget = 0;
    const std::uint8_t* patchedBase = nullptr;
    std::size_t patchedSize = 0;
    const std::uint8_t* originalBytes = nullptr;
};

MockCdalInspectState g_mockCdal;

std::uint32_t MockCdalHookCount() {
    return g_mockCdal.reportedTarget != 0 ? 1u : 0u;
}

std::int32_t MockCdalHookAt(std::uint32_t index, cmm::cdal_interop::CdalHookInfo* out) {
    if (index != 0 || !out || g_mockCdal.reportedTarget == 0) return -1;
    out->handle = 7u;
    out->kind = cmm::cdal_interop::CdalHookKind::Function;
    out->target = g_mockCdal.reportedTarget;
    out->owner = "ExternalCdalMod";
    out->priority = 0;
    out->id = 0;
    out->name = "";
    out->foreign = "";
    out->chain_index = 0;
    return 0;
}

std::int32_t MockCdalReadOriginal(std::uintptr_t target, void* out, std::size_t size,
                                  std::uint32_t* changed) {
    if (!target || !out || size == 0) return -1;
    std::memcpy(out, reinterpret_cast<const void*>(target), size);
    std::uint32_t didChange = 0;
    if (g_mockCdal.patchedBase && g_mockCdal.originalBytes && g_mockCdal.patchedSize > 0) {
        const auto patchStart = reinterpret_cast<std::uintptr_t>(g_mockCdal.patchedBase);
        const auto patchEnd = patchStart + g_mockCdal.patchedSize;
        const auto readEnd = target + size;
        const auto overlapStart = (target > patchStart) ? target : patchStart;
        const auto overlapEnd = (readEnd < patchEnd) ? readEnd : patchEnd;
        if (overlapStart < overlapEnd) {
            const std::size_t dstOffset = static_cast<std::size_t>(overlapStart - target);
            const std::size_t srcOffset = static_cast<std::size_t>(overlapStart - patchStart);
            const std::size_t overlapLen = static_cast<std::size_t>(overlapEnd - overlapStart);
            std::memcpy(static_cast<std::uint8_t*>(out) + dstOffset,
                        g_mockCdal.originalBytes + srcOffset,
                        overlapLen);
            didChange = 1;
        }
    }
    if (changed) *changed = didChange;
    return 0;
}

int TestCdalInspectAndHostHookCoexistence(const CrimsonModMenuApiV1& api) {
    g_mockCdal = {};
    g_mockCdal.reportedTarget = reinterpret_cast<std::uintptr_t>(&HookTargetSub);
    const cmm::cdal_interop::CdalInspectApi mockApi{
        &MockCdalHookCount,
        &MockCdalHookAt,
        &MockCdalReadOriginal
    };
    cmm::cdal_interop::SetCdalInspectOverrideForTests(&mockApi);

    // 1. CDAL 报告目标已存在钩子时，带 CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR 的请求应按 fail-closed 拒绝
    // 1. When CDAL reports an existing hook at the target, a request with CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR must fail closed
    AddFn origRejected = nullptr;
    CrimsonHookRequest rejectReq{sizeof(rejectReq), "cdal_reject_test", reinterpret_cast<void*>(&HookTargetSub),
                                 reinterpret_cast<void*>(&DetourSub), reinterpret_cast<void**>(&origRejected),
                                 0, CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR};
    const bool rejectedOk = api.install_hook("mod_cdal_reject", &rejectReq) == 0;

    // 2. 允许共存时，由本宿主独立使用自有引擎安装 Hook，卸载时因检测到 CDAL 同目标钩子而保留直通跳板（调用仍返回原值）
    // 2. When coexistence is allowed, the host installs with its own engine and keeps a pass-through relay on teardown because CDAL also hooks the target
    g_origSub = nullptr;
    CrimsonHookRequest coexReq{sizeof(coexReq), "cdal_coex_test", reinterpret_cast<void*>(&HookTargetSub),
                               reinterpret_cast<void*>(&DetourSub), reinterpret_cast<void**>(&g_origSub),
                               0, CRIMSON_HOOK_DEFAULT};
    const CrimsonHookHandle hCoex = api.install_hook("mod_cdal_coex", &coexReq);
    const bool installedOk = (hCoex != 0 && HookTargetSub(10, 4) == 9);
    CrimsonHookInfo hinfo{};
    hinfo.struct_size = sizeof(hinfo);
    const bool infoOk = (api.get_hook_info(hCoex, &hinfo) == 1 && hinfo.had_preexisting_detour == 1);
    const bool removedOk = (api.remove_hook("mod_cdal_coex", hCoex) == 1 && HookTargetSub(10, 4) == 6);

    // 3. 验证扫描器通过 cdal_read_original 匹配被跳转覆盖的原始序言字节
    // 3. Verify the scanner matches original prologue bytes overwritten by a jump via cdal_read_original
    std::uint8_t liveBuffer[16] = {
        0xE9, 0x11, 0x22, 0x33, 0x44, 0x90, 0x90, 0x90,
        0xC3, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC
    };
    const std::uint8_t originalPrologue[5] = { 0x48, 0x89, 0x5C, 0x24, 0x08 };
    g_mockCdal.patchedBase = liveBuffer;
    g_mockCdal.patchedSize = sizeof(originalPrologue);
    g_mockCdal.originalBytes = originalPrologue;

    CrimsonScanRequest scanReq{};
    scanReq.struct_size = sizeof(scanReq);
    scanReq.scope = CRIMSON_SCAN_SCOPE_ADDRESS_RANGE;
    scanReq.range_start = liveBuffer;
    scanReq.range_end = liveBuffer + sizeof(liveBuffer);
    scanReq.pattern_ida = "48 89 5C 24 08";
    scanReq.flags = CRIMSON_SCAN_REQUIRE_UNIQUE;
    CrimsonScanResult scanRes{};
    scanRes.struct_size = sizeof(scanRes);
    const bool scanOk = api.scan_pattern(&scanReq, &scanRes) == 1 &&
                        scanRes.status == CRIMSON_SCAN_STATUS_OK &&
                        scanRes.match_address == liveBuffer;

    cmm::cdal_interop::SetCdalInspectOverrideForTests(nullptr);
    g_mockCdal = {};

    SVC_CHECK(rejectedOk);
    SVC_CHECK(installedOk);
    SVC_CHECK(infoOk);
    SVC_CHECK(removedOk);
    SVC_CHECK(scanOk);
    return 0;
}

} // namespace

int TestManagedServices() {
    CrimsonModMenuApiV1 api{};
    SVC_CHECK(CrimsonModMenu_GetApi(CRIMSON_MOD_MENU_API_VERSION_1, &api, sizeof(api)) == 1);
    SVC_CHECK(CRIMSON_API_HAS(api, configure_mod_log));
    SVC_CHECK(CRIMSON_API_HAS(api, scan_pattern));
    SVC_CHECK(CRIMSON_API_HAS(api, install_hook));
    SVC_CHECK(CRIMSON_API_HAS(api, inspect_target_detour));

    if (TestManagedModLogging(api) != 0) return 1;
    if (TestAbstractMemoryScanner(api) != 0) return 1;
    if (TestMultiModManagedHooks(api) != 0) return 1;
    if (TestCdalInspectAndHostHookCoexistence(api) != 0) return 1;

    std::printf("[PASS] TestManagedServices (ManagedLog + Scanner + MultiModHooks + CdalInspectCoexistence)\n");
    return 0;
}
