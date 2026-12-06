/*
 * BSX - BlackSpace Extender: C ABI between BSX.asi and its plugins.
 *
 * BSX loads through Ultimate ASI Loader as BSX.asi and loads the DLLs in BSX/plugins itself. A plugin
 * is any DLL that exports two functions:
 *
 *   BSX_EXPORT const bsx_plugin_info* bsx_plugin_query(void);
 *       Says who the plugin is and what it needs. Called once, before any plugin is loaded, so it
 *       must not touch the game. Return NULL to opt out.
 *
 *   BSX_EXPORT int bsx_plugin_load(const bsx_interface* bsx);
 *       Called once, in load order, after every CDAL id the plugin listed has resolved and every
 *       plugin it requires has loaded. Return nonzero on success. The interface stays valid for
 *       the life of the process.
 *
 * Like cdal.h, this ABI is append-only: functions and fields are never removed or changed, and
 * structs carry their own size so they can grow. A plugin built against BSX API 1 keeps loading
 * on every later BSX.
 *
 * SPDX-License-Identifier: LicenseRef-CDAL-BSX-Source-Available-1.0
 */
#ifndef BSX_H
#define BSX_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define BSX_EXPORT __declspec(dllexport)
#else
#define BSX_EXPORT __attribute__((visibility("default")))
#endif

/* What bsx_interface.api_version holds; raised whenever functions, fields or events are added.
 *   1: BSX 0.1
 *   2: BSX 0.2: SAVE_LOADED, EQUIP_APPLIED and UNEQUIP_APPLIED; the interface helpers
 *      (unsubscribe, defer, settings, status, services) and min_api_version; player
 *      comparison flags; six request events (10-15); WORLD_READY (9) reserved and off;
 *      bsx_save_load_event.flags and the SAVE_LOAD replay (BSX_EVENT_FLAG_REPLAYED)
 *   3: opt-in STAT_CHANGE (16), typed after-call observations (17-24), and
 *      opt-in WORLD_READY (9), with requested_stage/follows_save appended to its payload;
 *      passive KEY (25) and BSX.Hotkeys/1; opt-in HIT/DEATH/REVIVE (26-28);
 *      opt-in BSX.CoSave/1 service;
 *      no existing interface or payload fields change */
#define BSX_API_VERSION 3u

#define BSX_STATUS_MAX_LENGTH 255u /* bytes, excluding the terminating NUL */

typedef enum bsx_result {
    BSX_OK = 0,
    BSX_E_ARGS = 1,          /* bad argument */
    BSX_E_UNKNOWN_EVENT = 2, /* this BSX doesn't send that event */
    BSX_E_NOT_FOUND = 3,     /* no plugin with that name/index, or no matching subscription */
    BSX_E_UNAVAILABLE = 4    /* the event's game hook could not be placed on this build (see bsx.log) */
} bsx_result;

typedef enum bsx_log_level {
    BSX_LOG_DEBUG = 0,
    BSX_LOG_INFO = 1,
    BSX_LOG_WARN = 2,
    BSX_LOG_ERROR = 3
} bsx_log_level;

/* Events. Callbacks run on the thread that sends the event and must return quickly. The game
 * events below (2 through 5) observe a game function as it is called, before it runs: BSX hooks the
 * function through CDAL's hook manager, by CDAL id, the first time a plugin subscribes, and
 * subscribe returns BSX_E_UNAVAILABLE if that hook can't be placed. The data pointer is valid only
 * during the callback. */
enum {
    /* Sent once, after BSX has tried to load every plugin. data: NULL. */
    BSX_EVENT_PLUGINS_LOADED = 1,
    /* Every frame, on the game thread, as Game::Update (CDAL id 33) starts. data: bsx_frame_event */
    BSX_EVENT_FRAME = 2,
    /* A save slot is about to load (SaveGame::LoadSlot, id 41). data: bsx_save_load_event. API 2:
     * a plugin built for API 2 or later that subscribes after a save already loaded gets that
     * load once more, on the game thread at a later frame, with BSX_EVENT_FLAG_REPLAYED set. */
    BSX_EVENT_SAVE_LOAD = 3,
    /* An item is about to be equipped (ClientEquipment::Equip, id 34). data: bsx_equip_event */
    BSX_EVENT_EQUIP = 4,
    /* An item is about to be unequipped (ClientEquipment::Unequip, id 35). data: bsx_equip_event */
    BSX_EVENT_UNEQUIP = 5
};

typedef struct bsx_frame_event {
    uint32_t struct_size;
    uint64_t frame;       /* counts from 1 at the first frame BSX saw */
} bsx_frame_event;

typedef struct bsx_save_load_event {
    uint32_t struct_size;
    uint64_t key;         /* the key the game passes (its third argument, read through the pointer); the same
                             0x7FFFFFFFFFFFFFFF for every local load seen on 3460 and 3576: use argument */
    uint32_t argument;    /* the fourth argument */
    uint32_t flags;       /* BSX_EVENT_FLAG_*; read it only when the BSX's api_version is 2 or later */
} bsx_save_load_event;

/* bsx_save_load_event.flags */
#define BSX_EVENT_FLAG_REPLAYED 1u /* the load happened before this subscription: a replay, not a new load */

typedef struct bsx_equip_event {
    uint32_t struct_size;
    void* equipment;      /* the equipment component, [[actor+0x68]+0x38] */
    uint16_t bucket;      /* inventory bucket of the item; 0xFFFF for unequip */
    uint16_t index;       /* index in that bucket; 0xFFFF for unequip */
    uint16_t tag;         /* slot tag */
} bsx_equip_event;

typedef void (*bsx_event_fn)(uint32_t event, const void* data, void* user);

/* What bsx_plugin_query returns. Keep it in static storage: BSX reads it after the call. */
typedef struct bsx_plugin_info {
    uint32_t struct_size;       /* sizeof(bsx_plugin_info) */
    uint32_t api_version;       /* BSX_API_VERSION the plugin was built against */
    const char* name;           /* unique, required: "My Plugin" */
    const char* version;        /* "1.2.0", or NULL */
    const char* author;         /* or NULL */
    const uint32_t* cdal_ids;   /* CDAL ids the plugin can't run without (cdal/ids.h), or NULL */
    uint32_t cdal_id_count;
    const char* const* requires_plugins; /* plugins that must load first; NULL-terminated, or NULL */
    const char* const* load_after;       /* plugins to load first when present; NULL-terminated, or NULL */
    uint32_t flags;                      /* BSX_PLUGIN_* flags */
    /* API 2: oldest API needed; 0 means api_version. Read only when api_version >= 2 AND
     * struct_size covers this field: on some ABIs it occupies API 1's trailing padding.
     * Newer headers can target this loader by declaring a supported minimum and checking
     * interface size/version before using optional fields. API-1 loaders ignore this field. */
    uint32_t min_api_version;
} bsx_plugin_info;

/* bsx_plugin_info.flags */
enum {
    /* Load in BSX's early phase: from the ASI loader's InitializeASI export, on the game's first
     * thread, before the game reads its archives, instead of after BSX's start delay. For plugins
     * that must hook startup. CDAL is ready, but most game systems don't exist yet. An early
     * plugin can only require other early plugins. Without an ASI loader that calls
     * InitializeASI, early plugins load at the start of the normal phase. */
    BSX_PLUGIN_EARLY = 1u << 0
};

typedef struct bsx_plugin bsx_plugin; /* a plugin as BSX sees it; opaque */

typedef enum bsx_plugin_state {
    BSX_PLUGIN_LOADED = 0,
    BSX_PLUGIN_DISABLED = 1, /* not loaded: see reason */
    BSX_PLUGIN_FAILED = 2    /* bsx_plugin_load returned 0 */
} bsx_plugin_state;

typedef struct bsx_plugin_status {
    uint32_t struct_size; /* set by the caller to sizeof(bsx_plugin_status) */
    const char* file;     /* file name in BSX/plugins, UTF-8 */
    const char* name;     /* from bsx_plugin_info, or the file name if the query failed */
    const char* version;  /* "" if none */
    bsx_plugin_state state;
    const char* reason;   /* why it is disabled or failed, "" when loaded */
} bsx_plugin_status;

/* What bsx_plugin_load receives. Every function is safe to call from any thread. */
typedef struct bsx_interface {
    uint32_t struct_size; /* sizeof(bsx_interface) of the BSX that is running */
    uint32_t api_version; /* BSX_API_VERSION of the BSX that is running */
    const char* bsx_version;       /* e.g. "0.4.0" */
    bsx_plugin* self;              /* this plugin; pass it to the functions below */
    const char* plugin_dir_utf8;   /* BSX/plugins, for the plugin's own config files */

    /* Writes "[name] message" to BSX/bsx.log. */
    void (*log)(bsx_plugin* self, bsx_log_level level, const char* message);

    /* Calls fn(event, data, user) each time the event is sent. */
    bsx_result (*subscribe)(bsx_plugin* self, uint32_t event, bsx_event_fn fn, void* user);

    /* Every plugin BSX found: the ones it tried to load, in load order, then the ones it disabled
     * before ordering (not a plugin, duplicate name, newer API, load order cycle). */
    uint32_t (*plugin_count)(void);
    bsx_result (*plugin_at)(uint32_t index, bsx_plugin_status* out);
    /* Nonzero if a plugin with that name is loaded. */
    int (*is_loaded)(const char* name);

    /* API 2 helpers. All earlier fields retain their positions.
     * Removes ALL registrations of fn for this plugin/event, regardless of user. Pending
     * snapshots are cancelled; waits for this plugin's callbacks on other threads to finish.
     * Callbacks already active on the calling thread (including recursive calls) may finish.
     * No removed registration runs after return; a later subscribe creates a new one.
     * Dispatch does not serialize different threads; synchronize shared plugin data.
     * Self-unsubscribe is supported, but callbacks must not form mutual unsubscribe waits
     * or wait for a worker unsubscribing this plugin. Prefer defer for such teardown.
     * Returns OK, NOT_FOUND, ARGS (NULL plugin/fn), or UNKNOWN_EVENT. */
    bsx_result (*unsubscribe)(bsx_plugin* self, uint32_t event, bsx_event_fn fn);

    /* Calls fn(user) once at the next FRAME, before FRAME subscribers, in accepted order.
     * Work queued during a drain or a FRAME callback waits for a later FRAME. Work queued
     * during load waits for successful load (and holds later queued work in order).
     * Enables FRAME even without subscribers; returns UNAVAILABLE if its hook fails.
     * Returns ARGS for NULL plugin/fn or a switched-off plugin. Pending work is dropped
     * with a log line on load failure or a callback exception. user is borrowed; BSX never
     * frees it. C++ exceptions and guarded faults stop the plugin's callbacks/services. */
    bsx_result (*defer)(bsx_plugin* self, void (*fn)(void* user), void* user);

    /* Read-only UTF-8 INI snapshot loaded before bsx_plugin_load, from <DLL name>.ini
     * beside that DLL (Example.dll.ini). Case-sensitive section/key; section NULL or ""
     * selects keys before any section. Whitespace is trimmed; ;/# start comment lines;
     * duplicate keys use the last value. Values are literal, with no quotes/escapes or
     * inline comments. Missing file/key uses the default. Integers are signed decimal;
     * malformed/out-of-range integers use the default. No plugin-owned allocations. */
    int32_t (*config_int)(bsx_plugin* self, const char* section, const char* key, int32_t fallback);
    /* Returns required bytes INCLUDING NUL, even on truncation. Writes NUL whenever
     * out != NULL and capacity > 0. NULL/0 permits a size query; NULL fallback means "". */
    size_t (*config_string)(bsx_plugin* self, const char* section, const char* key,
                            const char* fallback, char* out, size_t capacity);

    /* Copies at most BSX_STATUS_MAX_LENGTH bytes, replacing CR/LF with spaces; NULL clears.
     * Stored for a future status window and logged. NULL self is ignored. */
    void (*set_status)(bsx_plugin* self, const char* text);

    /* Process-local, case-sensitive service names (include a version in the name if needed).
     * ptr is borrowed and must remain valid for the process lifetime after publication.
     * A provider may replace its own pointer; another owner of the name returns ARGS.
     * NULL/empty name, NULL ptr/self or a switched-off provider returns ARGS.
     * Services become visible only after successful load and disappear on failure or
     * callback shutdown. Already borrowed pointers are not revoked; no ownership transfer. */
    bsx_result (*register_service)(bsx_plugin* self, const char* name, void* ptr);
    /* NULL for missing, invalid or switched-off services. */
    void* (*get_service)(const char* name);
} bsx_interface;

/* API 2 additions. Existing event numbers, payloads and interface fields are unchanged.
 * Completion callbacks run on the game thread at the next FRAME boundary, before FRAME
 * subscribers, after the observed native operations returned. No event is replayed for a
 * load completed before subscription. subscribe can return BSX_E_UNAVAILABLE independently
 * for each event. The checked native layouts are 2976, 3392, 3424, 3446, 3460, 3462 and 3479; other builds fail closed.
 * These are preview observations: native sites were checked offline, not traced in game. */
enum {
    /* Save-specific queue, successful field entry, terminal loading update after cleanup,
     * observed loading roots closed, unblocked input and camera output for this actor.
     * One notification per observed save generation. data: bsx_save_loaded_event. */
    BSX_EVENT_SAVE_LOADED = 6,
    /* Successful controlled-character slot insertion with a changed, valid record.
     * One notification per changed slot, not per button press. data: bsx_equipment_applied_event. */
    BSX_EVENT_EQUIP_APPLIED = 7,
    /* Successful removal with the tag now absent. Payload copies the OLD item before the
     * storage array can compact. data: bsx_equipment_applied_event. */
    BSX_EVENT_UNEQUIP_APPLIED = 8
};

enum { BSX_EQUIPMENT_CAUSE_UNKNOWN = 0 }; /* does not imply physical player input */

typedef struct bsx_save_loaded_event {
    uint32_t struct_size;
    uint32_t argument;    /* effective native save argument */
    uint64_t generation; /* changes on every observed loading request, including travel */
    uint64_t key;
    void* actor;         /* controlled actor; borrowed identity, never retain/dereference later */
} bsx_save_loaded_event;

typedef struct bsx_equipment_applied_event {
    uint32_t struct_size;
    uint32_t cause;       /* BSX_EQUIPMENT_CAUSE_UNKNOWN */
    uint64_t generation;
    void* actor;         /* borrowed identity */
    void* equipment;     /* borrowed component identity, not a removed item pointer */
    uint16_t tag;
    uint16_t row;
    uint32_t reserved;    /* zero */
    uint64_t item_word0;  /* opaque copied record word; NOT a proven stable item identifier */
    int64_t count;
    /* API 2: test struct_size before reading. Comparison at dispatch through CDAL IDs
     * 1/193/194; UNKNOWN (0) on missing IDs, null pointers or unreadable memory.
     * These bits do not change API-2 capture/filtering or establish actor lifetime. */
    uint32_t player_flags;
} bsx_equipment_applied_event;

/* More API 2 additions. Event numbers 1-8 and their payload field offsets are unchanged. */
enum {
    BSX_PLAYER_KNOWN = 1u << 0,      /* non-null controlled actor could be read */
    BSX_PLAYER_CONTROLLED = 1u << 1  /* payload actor equals that borrowed identity */
};

enum {
    /* API 3: on when a plugin subscribes (set [BSX] WorldReady=0 to disable), otherwise subscribe returns UNAVAILABLE.
     * Once per observed load on the game thread, before FRAME subscribers. Saves:
     * the first eligible FRAME within 120 frames after SAVE_LOADED; expiry logs
     * once and drops that generation's pending event. Other loads: the first
     * FRAME after terminal Update with field/input/camera/UI readiness witnesses.
     * Never title requests; no replay. data: bsx_world_ready_event. */
    BSX_EVENT_WORLD_READY = 9,
    /* Each RootTitle::Tick entry (37), not a once-only title transition. */
    BSX_EVENT_TITLE_SCREEN = 10,
    /* LoadingManager::QueueRequest entry (39); copies selectors via IDs 199/200. */
    BSX_EVENT_LOAD_REQUEST = 11,
    /* ClientEquipment::Swap entry (101); any paired slots, not proven weapon-only. */
    BSX_EVENT_WEAPON_SWAP = 12,
    /* UsableItem::Use entry (126); includes inventory callers, not just quick slots. */
    BSX_EVENT_QUICK_SLOT_USE = 13,
    /* Movie::Open entry (58), not playback success, end or every in-engine cutscene. */
    BSX_EVENT_MOVIE = 14,
    /* Hud::SetBattleStateClass entry (80); repeated equal values are not deduplicated. */
    BSX_EVENT_BATTLE_STATE = 15
};

/* Events 10-15 run synchronously on the native caller's thread BEFORE its function.
 * Thread identity and gameplay meaning need live traces on 2976/3392/3424. They do
 * not promise success. Each installs independently and can return UNAVAILABLE.
 * All pointers are borrowed identities; copy scalars/arrays during the callback. */
typedef struct bsx_world_ready_event {
    uint32_t struct_size;
    uint64_t generation; /* same request counter as SAVE_LOADED; may skip cancelled loads */
    void* actor;         /* borrowed controlled actor identity */
    /* API 3: the reserved API-2 prefix above keeps its offsets. */
    uint32_t requested_stage; /* copied selector of the final request, not loading progress */
    uint32_t follows_save;    /* 1 after SAVE_LOADED, 0 for a non-save request */
} bsx_world_ready_event;

typedef struct bsx_title_screen_event {
    uint32_t struct_size;
    void* root;
} bsx_title_screen_event;

typedef struct bsx_load_request_event {
    uint32_t struct_size;
    void* manager;
    uint8_t requested_stage; /* request selector, NOT loading progress */
    uint8_t previous_stage;  /* manager selector BEFORE the native call */
} bsx_load_request_event;

typedef struct bsx_weapon_swap_event {
    uint32_t struct_size;
    void* equipment;
    uint16_t slot;
    uint16_t slot2;
} bsx_weapon_swap_event;

typedef struct bsx_quick_slot_use_event {
    uint32_t struct_size;
    void* holder;
    void* actor;
    uint16_t storage;
    uint16_t index;
    uint16_t use_parameter; /* opaque: meaning unresolved */
    uint64_t amount;        /* native bits; quantity meaning inferred */
} bsx_quick_slot_use_event;

#define BSX_MOVIE_PATH_CAPACITY 512u
typedef struct bsx_movie_event {
    uint32_t struct_size;
    void* movie;
    uint32_t path_truncated;
    char path[BSX_MOVIE_PATH_CAPACITY]; /* bounded NUL-terminated copy; encoding unproven */
} bsx_movie_event;

typedef struct bsx_battle_state_event {
    uint32_t struct_size;
    void* hud;
    uint8_t in_battle;
} bsx_battle_state_event;

/* API 3 addition. Before-call observation on the native caller's thread; no success
 * or result value is promised. On when a plugin subscribes (set [BSX] StatChange=0 in bsx.ini to disable). */
enum { BSX_EVENT_STAT_CHANGE = 16 };
enum {
    BSX_STAT_SOURCE_NULL = 0,
    BSX_STAT_SOURCE_ACTOR = 1,   /* primary vptr matches an actor vtable in IDs 6/62/83/203 */
    BSX_STAT_SOURCE_UNKNOWN = 2  /* non-null, unreadable or unrecognized; never follow +0x68 */
};
typedef struct bsx_stat_change_event {
    uint32_t struct_size;
    uint32_t source_kind; /* BSX_STAT_SOURCE_* */
    void* stat_container;
    uint16_t stat_id;
    int64_t delta;        /* signed native delta; not the amount actually applied */
    void* source_raw;     /* fifth native argument, an actor or NULL in checked callers */
    void* source_actor;   /* source_raw for a recognized actor, NULL otherwise */
} bsx_stat_change_event;

/* API 3 after-call observations. No existing payload or interface field changes.
 * Subscribe with min_api_version = 3 (0 also requires the declared api_version).
 * API-2 loaders refuse that minimum before load; API-2 plugins still load on API 3.
 * These callbacks run synchronously on the native caller's thread after the rest of
 * CDAL's hook chain returns normally, including failures. A lower hook can substitute
 * a result or skip the game function. No event is sent on native exception/unwind.
 * This is NOT world readiness, equipment application or playback completion: events
 * 6-8 retain their own contracts. No replay. All pointers are borrowed identities.
 * Each event requires an exact CDAL database for the running build with its IDs stored and checked.
 */
enum {
    BSX_EVENT_SAVE_LOAD_AFTER = 17,
    BSX_EVENT_EQUIP_AFTER = 18,
    BSX_EVENT_UNEQUIP_AFTER = 19,
    BSX_EVENT_LOAD_REQUEST_AFTER = 20,
    BSX_EVENT_WEAPON_SWAP_AFTER = 21,
    BSX_EVENT_QUICK_SLOT_USE_AFTER = 22,
    BSX_EVENT_MOVIE_AFTER = 23,
    BSX_EVENT_BATTLE_STATE_AFTER = 24
};

typedef struct bsx_save_load_after_event {
    uint32_t struct_size;
    uint64_t key;            /* copied before the call */
    uint32_t argument;       /* requested argument, not the effective stored argument */
    uint32_t flags;          /* zero: after events are never replayed */
    void* native_result;    /* returned pointer identity; do not dereference or retain */
    uint32_t result;         /* copied from native_result after return; raw native code */
} bsx_save_load_after_event;

typedef struct bsx_equip_after_event {
    uint32_t struct_size;
    void* equipment;
    uint16_t bucket;
    uint16_t index;
    uint16_t tag;
    void* native_result;
    int32_t result;          /* copied native result; zero is native success, not application */
} bsx_equip_after_event;

typedef struct bsx_unequip_after_event {
    uint32_t struct_size;
    void* equipment;
    uint16_t bucket;         /* 0xFFFF, as in UNEQUIP */
    uint16_t index;          /* 0xFFFF */
    uint16_t tag;
    void* native_result;
    int32_t result;
} bsx_unequip_after_event;

typedef struct bsx_load_request_after_event {
    uint32_t struct_size;
    void* manager;
    uint8_t requested_stage; /* copied from the request before the call */
    uint8_t previous_stage;  /* copied from the manager before the call */
    uint8_t current_stage;   /* manager selector after return, NOT loading progress */
} bsx_load_request_after_event;

typedef struct bsx_weapon_swap_after_event {
    uint32_t struct_size;
    void* equipment;
    uint16_t slot;
    uint16_t slot2;
    void* native_result;
    int32_t result;
} bsx_weapon_swap_after_event;

typedef struct bsx_quick_slot_use_after_event {
    uint32_t struct_size;
    void* holder;
    void* actor;
    uint16_t storage;
    uint16_t index;
    uint16_t use_parameter;
    uint64_t amount;
    void* native_result;
    int32_t result;          /* the auxiliary output is forwarded but never read */
} bsx_quick_slot_use_after_event;

typedef struct bsx_movie_after_event {
    uint32_t struct_size;
    void* movie;
    uint32_t path_truncated;
    char path[BSX_MOVIE_PATH_CAPACITY]; /* copied before the call, same rules as MOVIE */
    uint8_t result;          /* native bool, 0 or 1; opening is not playback completion */
} bsx_movie_after_event;

typedef struct bsx_battle_state_after_event {
    uint32_t struct_size;
    void* hud;
    uint8_t in_battle;       /* requested bool; the void setter returned, no success code */
} bsx_battle_state_after_event;

/* API 3: optional host-owned service. No bsx_interface layout change.
 * get_service(BSX_COSAVE_SERVICE) returns NULL unless CoSave=1, WorldReady=1 and
 * the native observations installed. All callbacks run on the observed FRAME
 * thread; save is synchronous at publication, data loads at/after matching
 * WORLD_READY. A PENDING reset can arrive earlier on FRAME during a slot switch.
 * Readers/writers and their bytes are borrowed for that callback only. */
#define BSX_COSAVE_SERVICE "BSX.CoSave/1"
#define BSX_COSAVE_MAX_BYTES 65536u
typedef uint64_t bsx_cosave_handle;
enum {
    BSX_COSAVE_PRESENT = 0,
    BSX_COSAVE_MISSING = 1,
    BSX_COSAVE_MISMATCH = 2,
    BSX_COSAVE_PENDING = 3
};
typedef struct bsx_cosave_writer {
    uint32_t struct_size;
    uint32_t capacity;
    void* context;
    /* One complete blob. Copies bytes; a second write or overflow rejects it. */
    bsx_result (*write)(void* context, const void* bytes, uint32_t size);
} bsx_cosave_writer;
typedef struct bsx_cosave_reader {
    uint32_t struct_size;
    uint32_t status; /* PRESENT includes a valid zero-byte blob; otherwise no bytes */
    const void* bytes;
    uint32_t size;
} bsx_cosave_reader;
typedef struct bsx_cosave_callbacks {
    uint32_t struct_size;
    int (*save)(void* user, bsx_cosave_writer* writer); /* zero discards this owner */
    void (*load)(void* user, const bsx_cosave_reader* reader); /* reset on no data */
    void* user;
} bsx_cosave_callbacks;
typedef struct bsx_cosave_service_v1 {
    uint32_t struct_size;
    uint32_t version;
    /* Stable lowercase [a-z0-9_-], 1..64 bytes. The host prefixes the owning DLL
     * filename, so names cannot claim another plugin's files. Duplicate refused.
     * Lua uses a separate registration per script. At most 128 registrations. */
    bsx_result (*register_data)(bsx_plugin* owner, const char* name,
                               const bsx_cosave_callbacks*, bsx_cosave_handle* out);
    /* Cancels work and drains callbacks. Call before freeing user or reloading. */
    bsx_result (*unregister_data)(bsx_plugin* owner, bsx_cosave_handle);
    /* True only after this registration received the current slot's load/reset.
     * False while loading/deleted/unavailable. Does not promise disk persistence. */
    int (*ready)(bsx_plugin* owner, bsx_cosave_handle);
} bsx_cosave_service_v1;

/* API 3: passive Windows keyboard observations, copied at the window and delivered
 * before FRAME subscribers on the first FRAME thread. No replay, text input,
 * controller input or game-action mapping. The observer never consumes messages.
 * Requires [BSX] Keys=1 (default), a window and FRAME. See bsx/hotkeys.h. */
enum { BSX_EVENT_KEY = 25 };
#define BSX_KEY_MOD_CTRL  1u
#define BSX_KEY_MOD_ALT   2u
#define BSX_KEY_MOD_SHIFT 4u
#define BSX_KEY_MOD_WIN   8u
#define BSX_KEY_EXTENDED 1u
#define BSX_KEY_RESET    2u
/* [BSX] Gamepad=1 (default 0): a controller button, polled with XInput at FRAME. virtual_key is a
 * Windows VK_GAMEPAD_* code (0xC3..0xDA), scan_code the controller index 0..3, modifiers 0. */
#define BSX_KEY_GAMEPAD  4u

typedef struct bsx_key_event {
    uint32_t struct_size;
    uint32_t virtual_key; /* Windows VK, 1..255; 0 is a reset marker; VK_GAMEPAD_* with BSX_KEY_GAMEPAD */
    uint32_t scan_code;   /* message bits 16..23; see BSX_KEY_EXTENDED */
    uint32_t down;        /* 1 down, 0 up */
    uint32_t repeat;      /* 1 for a repeated down (message bit 30), otherwise 0 */
    uint32_t modifiers;   /* BSX_KEY_MOD_* at observation, after this transition */
    uint32_t repeat_count; /* message bits 0..15; 0 for synthetic resets */
    uint32_t flags;       /* BSX_KEY_*: RESET releases held keys then sends VK 0 */
} bsx_key_event;

/* API 3: on when a plugin subscribes (set [BSX] CombatEvents=0 to disable).
 * Needs an exact CDAL database with the combat IDs stored and checked; all callbacks run
 * at a later FRAME, before FRAME subscribers. Native client realm does not prove
 * caller-thread affinity. Payloads own scalars only; no pointer survives capture.
 * Queue loss is logged. Loading requests/title ticks discard pending observations
 * and reset transition tracking. Keys are transient identities within generation.
 * No damage, weapon, critical/block/parry or credited-killer field is established.
 * In particular source_key is NOT a killer key. No KILL event is implemented. */
enum {
    BSX_EVENT_HIT = 26,    /* ID 381 returned: target-result observation, not proof of damage */
    BSX_EVENT_DEATH = 27,  /* ID 387 returned zero, with a captured not-dead -> dead edge */
    BSX_EVENT_REVIVE = 28  /* ID 391 returned zero, with a captured dead -> not-dead edge */
};
typedef struct bsx_hit_event {
    uint32_t struct_size;
    uint32_t attacker_key; /* raw decoded key; zero means unknown */
    uint32_t target_key;
    uint32_t skill_key;    /* definition key, not a weapon instance */
    uint64_t sequence;     /* shared enqueue order across the three observations */
    uint64_t generation;   /* local cancellation epoch, not a save/world identifier */
    uint32_t producer_thread; /* OS thread ID at capture; callback runs on FRAME */
} bsx_hit_event;
typedef struct bsx_death_event {
    uint32_t struct_size;
    uint32_t actor_key;
    uint32_t source_key;   /* raw notification source; zero means unknown */
    uint64_t sequence;
    uint64_t generation;
    uint32_t producer_thread;
} bsx_death_event;
typedef struct bsx_revive_event {
    uint32_t struct_size;
    uint32_t actor_key;
    uint64_t sequence;
    uint64_t generation;
    uint32_t producer_thread;
} bsx_revive_event;

/* Optional BSX.asi export for standalone .asi mods (not BSX plugins):
 *   void* bsx_get_service(const char* name);
 * Acquire BSX.asi with GetModuleHandleExA and resolve "bsx_get_service" via GetProcAddress.
 * Safe from any thread; returns NULL before BSX finishes initializing, for unknown or
 * disabled services, or for BSX-internal services. Reacquire before use if the provider
 * plugin may be switched off. */
typedef void* (*bsx_get_service_fn)(const char* name);

#ifdef __cplusplus
}
#endif

#endif /* BSX_H */
