/* SPDX-License-Identifier: LicenseRef-CDAL-BSX-Source-Available-1.0 */
#ifndef BSX_EXTERNAL_MENU_H
#define BSX_EXTERNAL_MENU_H
#include "bsx.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Built-in BSX API 3 service for external mod-menu bridge plugins.
 * Acquire via api->get_service(BSX_EXTERNAL_MENU_HOST_SERVICE) inside a BSX
 * plugin (hidden from standalone .asi bsx_get_service lookups). Check
 * struct_size, api_version, and function pointers before calling.
 *
 * While a plugin has an active registration, get_service("BSX.ExternalMenu.State/1")
 * (and bsx_get_service) returns a loader-owned bsx_overlay_state_service_v1 proxy
 * whose fields stay immutable for the loader's lifetime.
 *
 * Registration is allowed during bsx_plugin_load; is_open calls begin only after
 * the plugin finishes loading successfully. Calls may arrive from any thread.
 * is_open must return promptly and must not reenter unregister_external_menu
 * (which returns BSX_E_ARGS if called from inside is_open) or block on a thread
 * waiting for unregister_external_menu.
 *
 * unregister_external_menu stops new calls and waits for in-flight is_open calls
 * on other threads to complete before returning, so the plugin can safely tear
 * down context afterward. Concurrent unregister calls from the owning plugin
 * also wait for drain completion before returning.
 *
 * The proxy struct is reused across registrations: after unregister it returns 0
 * until a later registration is active. Consumers should still reacquire the
 * service via get_service before reuse rather than caching it across reloads.
 *
 * Backward compatibility: raw register_service(self, "BSX.ExternalMenu.State/1", ...)
 * continues to work as a fallback when no managed registration is active. */
#define BSX_EXTERNAL_MENU_HOST_SERVICE "BSX.ExternalMenu.Host/1"
#define BSX_EXTERNAL_MENU_HOST_VERSION 1u
#define BSX_EXTERNAL_MENU_REGISTRATION_VERSION 1u

#ifndef BSX_EXTERNAL_MENU_STATE_SERVICE_V1
#define BSX_EXTERNAL_MENU_STATE_SERVICE_V1 "BSX.ExternalMenu.State/1"
#endif

#ifndef BSX_OVERLAY_STATE_VERSION
#define BSX_OVERLAY_STATE_VERSION 1u
#endif

#ifndef BSX_OVERLAY_STATE_SERVICE_V1_DEFINED
#define BSX_OVERLAY_STATE_SERVICE_V1_DEFINED
typedef struct bsx_overlay_state_service_v1 {
    uint32_t struct_size;
    uint32_t api_version;  /* BSX_OVERLAY_STATE_VERSION */
    void* context;         /* owned by the service provider; opaque */
    uint8_t (*is_open)(void* context); /* nonzero while the menu owns input */
} bsx_overlay_state_service_v1;
#endif

typedef struct bsx_external_menu_registration {
    uint32_t struct_size;  /* sizeof(bsx_external_menu_registration) */
    uint32_t api_version;  /* BSX_EXTERNAL_MENU_REGISTRATION_VERSION */
    void* context;         /* borrowed, copied: provider callback context */
    uint8_t (*is_open)(void* context); /* required; nonzero while capture should stay released */
} bsx_external_menu_registration;

typedef struct bsx_external_menu_host_service_v1 {
    uint32_t struct_size;
    uint32_t api_version;  /* BSX_EXTERNAL_MENU_HOST_VERSION */
    bsx_result (*register_external_menu)(bsx_plugin* self,
                                         const bsx_external_menu_registration* registration);
    bsx_result (*unregister_external_menu)(bsx_plugin* self);
} bsx_external_menu_host_service_v1;

#ifdef __cplusplus
}
#endif
#endif
