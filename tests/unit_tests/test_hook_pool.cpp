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
}

int TestMethodHookPool() {
    if (RunHookPoolTest()) return 1;
    std::printf("[PASS] TestMethodHookPool\n");
    return 0;
}
