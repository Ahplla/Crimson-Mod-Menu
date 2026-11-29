// 唯一功能协商入口；版本适配器负责同一张表的布局与容量校验。
// Single capability negotiation entry; version adapters validate the shared table layout and capacity.
#include "crimson_mod_menu_api.h"
#include "cmm_api_versions.h"

extern "C" CRIMSON_HOST_API int CrimsonModMenu_GetApi(uint32_t api_version, void* out_api, uint32_t out_size) {
    switch (api_version) {
        case CRIMSON_MOD_MENU_API_VERSION_1:
            return cmm::api::CopyV1(out_api, out_size);
        default:
            return 0;
    }
}
