// SPDX-License-Identifier: LicenseRef-CDAL-BSX-Source-Available-1.0
#pragma once
#include <bsx/bsx.h>

/* Built-in get_service("BSX.Status/1"). Fixed, copied UTF-8 fields (possibly
 * truncated), NUL terminated. No borrowed strings or locks cross the boundary.
 * Any thread; count/at are not one atomic snapshot while plugins are loading.
 * This table is frozen. A different layout needs a different service name. */
typedef struct bsx_status_row_v1 {
    char file[260], name[256], version[64];
    bsx_plugin_state state;
    char reason[1024], status[1025];
} bsx_status_row_v1;
typedef struct bsx_status_service_v1 {
    uint32_t struct_size, api_version;
    uint32_t (*count)(void);
    bsx_result (*at)(uint32_t index, bsx_status_row_v1* out);
} bsx_status_service_v1;

/* Optional BSX.Lua.Status/1 provider. BSX.Status/1 appends these copied rows to
 * its plugin rows; bsx_interface.plugin_count/at remain plugin-only. Script
 * file is "scripts/<folder>", status includes errors=N and last error text.
 * count returns BSX_E_UNAVAILABLE before the first FRAME snapshot. All calls
 * are thread-safe; never hold a loader lock while calling the provider.
 * Frozen layout, no ownership transfer; reacquire through get_service. */
#define BSX_SCRIPT_STATUS_SERVICE "BSX.Lua.Status/1"
typedef struct bsx_script_status_service_v1 {
    uint32_t struct_size, api_version;
    void* context;
    bsx_result (*count)(void* context, uint32_t* out);
    bsx_result (*at)(void* context, uint32_t index, bsx_status_row_v1* out);
} bsx_script_status_service_v1;
