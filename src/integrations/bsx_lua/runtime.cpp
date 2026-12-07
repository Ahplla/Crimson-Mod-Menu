#include "adapter.h"
#include "bridge_installer.h"
#include <windows.h>

namespace cmm::bsx_lua {
namespace {
HANDLE worker{}, stop_event{};
struct Providers {
    HMODULE bsx{}, lua{};
    ~Providers() {
        if (lua) FreeLibrary(lua);
        if (bsx) FreeLibrary(bsx);
    }
};
DWORD WINAPI Run(void* parameter) {
    const auto api = *static_cast<CrimsonModMenuApiV1*>(parameter);
    delete static_cast<CrimsonModMenuApiV1*>(parameter);
    try {
        Adapter adapter(api);
        Providers modules;
        while (WaitForSingleObject(stop_event, 150) == WAIT_TIMEOUT) {
            // 只连接已加载的官方运行库；模块引用保护代码，服务每轮重新查询。
            // Connect only to loaded official runtimes; references retain code and services are reacquired every poll.
            if (!modules.bsx) GetModuleHandleExW(0, L"BSX.asi", &modules.bsx);
            if (!modules.lua) GetModuleHandleExW(0, L"BSX.Lua.dll", &modules.lua);
            auto lookup = modules.bsx && modules.lua
                ? reinterpret_cast<Adapter::Lookup>(GetProcAddress(modules.bsx, "bsx_get_service")) : nullptr;
            adapter.Poll(lookup);
        }
        adapter.Stop();
    } catch (...) {
        OutputDebugStringW(L"Crimson Mod Menu: BSX Lua adapter stopped after an exception.\n");
    }
    return 0;
}
}
void Start() {
    if (worker) return;
    // 启动前检测到 BSX/plugins 时自动解压并校对配套外部菜单桥接插件
    // Automatically decompress and verify the companion external-menu bridge plugin when BSX/plugins is present before startup
    EnsureBsxBridgeInstalledForCurrentModule();
    CrimsonModMenuApiV1 api{};
    if (!CrimsonModMenu_GetApi(1, &api, sizeof(api)) ||
        !CRIMSON_API_HAS(api, register_mod) || !CRIMSON_API_HAS(api, unregister_mod) ||
        !CRIMSON_API_HAS(api, refresh) || !CRIMSON_API_HAS(api, update_tab_content) ||
        !CRIMSON_API_HAS(api, set_tab_managed)) return;
    stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!stop_event) return;
    // 生命周期入口仅由宿主工作线程调用；进程终止时不析构仍可 join 的 C++ 线程。
    // Only the host worker calls lifecycle entry points; process exit does not destroy a joinable C++ thread.
    auto* copy = new (std::nothrow) CrimsonModMenuApiV1(api);
    if (copy) worker = CreateThread(nullptr, 0, Run, copy, 0, nullptr);
    if (!worker) {
        delete copy;
        CloseHandle(stop_event); stop_event = nullptr;
    }
}
void Stop() {
    if (!worker) return;
    SetEvent(stop_event);
    WaitForSingleObject(worker, INFINITE);
    CloseHandle(worker); worker = nullptr;
    CloseHandle(stop_event); stop_event = nullptr;
}
}
