#pragma once
#include "crimson_mod_menu_api.h"

// 保留旧客户端导出声明；新接入通过 CrimsonModMenu_GetApi 的统一函数表使用启停功能。
// Retain legacy export declarations; new integrations access enable operations through the CrimsonModMenu_GetApi table.
#ifdef __cplusplus
extern "C" {
#endif
CRIMSON_HOST_API int CrimsonModMenu_IsModEnabled(const char* mod_id);
CRIMSON_HOST_API int CrimsonModMenu_SetEnabledListener(const char* mod_id, CrimsonModEnabledChangedFn on_changed,
                                                       void* user_data, uint32_t flags);
#ifdef __cplusplus
}
#endif
