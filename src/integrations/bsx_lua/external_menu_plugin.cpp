#include "crimson_mod_menu_api.h"
#include <bsx/external_menu.h>
#include <windows.h>

namespace {

// 本文件：可选配套 BSX 插件，向 BSX 注册 Crimson Mod Menu 外部菜单开关状态
// This file: optional companion BSX plugin registering Crimson Mod Menu open state with BSX
using GetApiFn = int (*)(uint32_t, CrimsonModMenuApiV1*, uint32_t);

struct BridgeState {
    const bsx_interface* bsx = nullptr;
    const bsx_external_menu_host_service_v1* host = nullptr;
    bool registered_managed = false;
};

BridgeState g_state{};

// 查询统一 API 中的输入捕获状态，兼容只公开主菜单状态的旧宿主。
// Query input capture from the unified API, with compatibility for hosts that only expose main menu visibility.
uint8_t QueryExternalMenuOpen(void*) {
    const HMODULE hostModule = GetModuleHandleW(L"CrimsonModMenu.asi");
    if (!hostModule) return 0u;
    const auto getApi = reinterpret_cast<GetApiFn>(
        GetProcAddress(hostModule, "CrimsonModMenu_GetApi"));
    if (!getApi) return 0u;
    CrimsonModMenuApiV1 api{};
    if (!getApi(CRIMSON_MOD_MENU_API_VERSION_1, &api, sizeof(api))) return 0u;
    if (CRIMSON_API_HAS(api, is_input_captured)) return api.is_input_captured() ? 1u : 0u;
    return CRIMSON_API_HAS(api, is_menu_open) && api.is_menu_open() ? 1u : 0u;
}

bsx_overlay_state_service_v1 g_fallback_service{
    sizeof(bsx_overlay_state_service_v1),
    BSX_OVERLAY_STATE_VERSION,
    nullptr,
    &QueryExternalMenuOpen
};

const bsx_plugin_info g_plugin_info{
    sizeof(bsx_plugin_info),
    BSX_API_VERSION,
    "CrimsonModMenu.BsxBridge",
    "1.0.0",
    "Crimson Mod Menu",
    nullptr,
    0,
    nullptr,
    nullptr,
    0,
    1
};

} // namespace

// BSX 插件元数据查询入口
// BSX plugin metadata query entry point
extern "C" BSX_EXPORT const bsx_plugin_info* bsx_plugin_query(void) {
    return &g_plugin_info;
}

// BSX 插件加载入口：优先通过 BSX.ExternalMenu.Host/1 注册可排空代理，否则回退到原始 register_service
// BSX plugin load entry point: prefer BSX.ExternalMenu.Host/1 drainable proxy, falling back to raw register_service
extern "C" BSX_EXPORT int bsx_plugin_load(const bsx_interface* api) {
    if (!api || api->struct_size < sizeof(bsx_interface) || !api->get_service) {
        return 0;
    }
    g_state = {};
    g_state.bsx = api;

    const auto* host = static_cast<const bsx_external_menu_host_service_v1*>(
        api->get_service(BSX_EXTERNAL_MENU_HOST_SERVICE));
    if (host &&
        host->struct_size >= sizeof(bsx_external_menu_host_service_v1) &&
        host->api_version == BSX_EXTERNAL_MENU_HOST_VERSION &&
        host->register_external_menu &&
        host->unregister_external_menu) {
        bsx_external_menu_registration reg{};
        reg.struct_size = sizeof(reg);
        reg.api_version = BSX_EXTERNAL_MENU_REGISTRATION_VERSION;
        reg.context = nullptr;
        reg.is_open = &QueryExternalMenuOpen;
        if (host->register_external_menu(api->self, &reg) == BSX_OK) {
            g_state.host = host;
            g_state.registered_managed = true;
            return 1;
        }
    }

    if (api->register_service &&
        api->register_service(api->self, BSX_EXTERNAL_MENU_STATE_SERVICE_V1, &g_fallback_service) == BSX_OK) {
        return 1;
    }
    return 0;
}

// BSX 插件卸载入口：通过 unregister_external_menu 排空跨线程 is_open 回调
// BSX plugin unload entry point: drain cross-thread is_open callbacks via unregister_external_menu
extern "C" BSX_EXPORT void bsx_plugin_unload(void) {
    if (g_state.registered_managed && g_state.bsx && g_state.host && g_state.host->unregister_external_menu) {
        g_state.host->unregister_external_menu(g_state.bsx->self);
    }
    g_state = {};
}
