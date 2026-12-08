#include "overlay/hook/cmm_method_hook_pool.h"
#include <MinHook.h>
#include <cstdio>
#include <thread>

namespace {
using TestFn = HRESULT(STDMETHODCALLTYPE*)(int);
volatile int offsets[9]{1, 2, 3, 4, 5, 6, 7, 8, 9};
HANDLE entered = nullptr, resume = nullptr;
std::atomic<bool> block{false};

template<int Slot> __declspec(noinline) HRESULT STDMETHODCALLTYPE Target(int value) {
    return value + offsets[Slot];
}

HRESULT Handler(TestFn original, int value) {
    if (block.load()) { SetEvent(entered); WaitForSingleObject(resume, 5000); }
    return original(value) + 100;
}
using Pool = cmm::hook::MethodHookPool<TestFn, &Handler>;

// 实际安装多个不同函数入口，验证转发身份、容量以及禁用后在途跳板仍可调用。
// Install real hooks on distinct entries to verify forwarding identity, capacity, and in-flight trampoline use after disable.
int RunHookPoolTest() {
#define POOL_CHECK(test) do { if (!(test)) { std::fprintf(stderr, "Hook pool failed at %d: %s\n", __LINE__, #test); return 1; } } while (false)
    const auto initialized = MH_Initialize();
    POOL_CHECK(initialized == MH_OK || initialized == MH_ERROR_ALREADY_INITIALIZED);
    cmm::hook::SetRuntimeHooksTeardownState(cmm::hook::kRuntimeHooksActive);
    TestFn volatile functions[]{&Target<0>, &Target<1>, &Target<2>, &Target<3>, &Target<4>,
                               &Target<5>, &Target<6>, &Target<7>, &Target<8>};
    struct Cleanup {
        ~Cleanup() {
            std::vector<cmm::hook::FunctionHook*> hooks;
            Pool::AppendHooks(hooks);
            cmm::hook::DisableFunctionHooks(hooks);
            if (cmm::hook::WaitForRuntimeHookCallsToDrain(5000)) cmm::hook::RemoveFunctionHooks(hooks);
            if (entered) CloseHandle(entered);
            if (resume) CloseHandle(resume);
            entered = resume = nullptr;
        }
    } cleanup;
    for (int i = 0; i < 8; ++i) {
        POOL_CHECK(Pool::Install(reinterpret_cast<void*>(functions[i])));
        POOL_CHECK(Pool::Install(reinterpret_cast<void*>(functions[i])));
        POOL_CHECK(functions[i](10) == 111 + i);
    }
    POOL_CHECK(!Pool::Install(reinterpret_cast<void*>(functions[8])));
    POOL_CHECK(functions[8](10) == 19);
    entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    resume = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    POOL_CHECK(entered && resume);
    block.store(true);
    HRESULT result = E_FAIL;
    std::thread worker([&] { result = functions[1](20); });
    const auto observed = WaitForSingleObject(entered, 5000);
    std::vector<cmm::hook::FunctionHook*> hooks;
    Pool::AppendHooks(hooks);
    const bool disabled = cmm::hook::DisableFunctionHooks(hooks);
    const bool pending = !cmm::hook::WaitForRuntimeHookCallsToDrain(0);
    SetEvent(resume);
    worker.join();
    block.store(false);
    POOL_CHECK(observed == WAIT_OBJECT_0 && disabled && pending && result == 122);
    POOL_CHECK(functions[1](20) == 22);
    return 0;
}

// 回归测试：14 字节内联跳转（FF 25 00 00 00 00 <addr>）被 MinHook 链式挂钩后，再被后来的 14 字节跳转覆写入口 +6 字节时，跳板不得回跳新钩子引发无限递归
// Regression test: when a 14-byte inline jump (FF 25 00 00 00 00 <addr>) is chained by MinHook and a later 14-byte detour overwrites target+6, the trampoline must not jump back into the new hook and recurse infinitely
TestFn g_chainMidOriginal = nullptr;
TestFn g_chainOuterNext = nullptr;
std::atomic<int> g_chainOuterCalls{0};

HRESULT STDMETHODCALLTYPE ChainInnerDetour(int value) {
    return value + 1;
}

HRESULT STDMETHODCALLTYPE ChainMidDetour(int value) {
    return g_chainMidOriginal(value) + 1000;
}

HRESULT STDMETHODCALLTYPE ChainOuterDetour(int value) {
    if (g_chainOuterCalls.fetch_add(1) > 4) return E_FAIL;
    return g_chainOuterNext(value) + 10000;
}

int RunChainedInlineDetourTest() {
    auto* stub = static_cast<std::uint8_t*>(
        VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    POOL_CHECK(stub != nullptr);
    struct FreeStub {
        std::uint8_t* ptr;
        ~FreeStub() { if (ptr) VirtualFree(ptr, 0, MEM_RELEASE); }
    } freeStub{stub};

    // 1. 模拟已有模组（ModA）在入口写入 14 字节 FF 25 00 00 00 00 <ChainInnerDetour>
    // 1. Simulate an existing mod (ModA) writing a 14-byte FF 25 00 00 00 00 <ChainInnerDetour> at entry
    stub[0] = 0xFF; stub[1] = 0x25;
    std::memset(stub + 2, 0, 4);
    const std::uintptr_t innerAddr = reinterpret_cast<std::uintptr_t>(&ChainInnerDetour);
    std::memcpy(stub + 6, &innerAddr, sizeof(innerAddr));
    FlushInstructionCache(GetCurrentProcess(), stub, 16);

    // 2. 使用 MinHook（InstallFunctionHooks）在已有 14 字节跳板上链式安装中间钩子
    // 2. Chain our middle hook onto the existing 14-byte detour via InstallFunctionHooks (MinHook)
    cmm::hook::FunctionHook midHook{};
    g_chainMidOriginal = nullptr;
    POOL_CHECK(cmm::hook::InstallFunctionHooks({
        {&midHook, stub, reinterpret_cast<void*>(&ChainMidDetour), reinterpret_cast<void**>(&g_chainMidOriginal)}
    }));
    POOL_CHECK(g_chainMidOriginal != nullptr);

    // 3. 解析 MinHook 写入入口的 E9 目标（即中继跳板），再模拟后来者（如 Steam Overlay）覆写前 14 字节（含 stub+6）为新钩子
    // 3. Resolve MinHook's E9 entry target (its relay), then simulate a later hooker (such as Steam Overlay) overwriting bytes 0..13 (including stub+6)
    POOL_CHECK(stub[0] == 0xE9);
    std::int32_t rel = 0;
    std::memcpy(&rel, stub + 1, sizeof(rel));
    g_chainOuterNext = reinterpret_cast<TestFn>(stub + 5 + rel);

    const std::uintptr_t outerAddr = reinterpret_cast<std::uintptr_t>(&ChainOuterDetour);
    stub[0] = 0xFF; stub[1] = 0x25;
    std::memset(stub + 2, 0, 4);
    std::memcpy(stub + 6, &outerAddr, sizeof(outerAddr));
    FlushInstructionCache(GetCurrentProcess(), stub, 16);

    // 4. 调用入口：必须按 Outer -> Mid -> Inner 顺序各执行一次，绝不回跳 Outer 造成栈溢出
    // 4. Invoke entry: must run Outer -> Mid -> Inner once each without jumping back into Outer and overflowing the stack
    g_chainOuterCalls.store(0);
    const HRESULT chained = reinterpret_cast<TestFn>(stub)(7);
    POOL_CHECK(g_chainOuterCalls.load() == 1);
    POOL_CHECK(chained == 11008);
    return 0;
}
}

int TestMethodHookPool() {
    if (RunHookPoolTest()) return 1;
    if (RunChainedInlineDetourTest()) return 1;
    std::printf("[PASS] TestMethodHookPool\n");
    return 0;
}
