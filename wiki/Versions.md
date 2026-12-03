# Versions and Compatibility

## Version dimensions

| Version dimension | Value | Meaning |
| --- | --- | --- |
| Product version | 1.0.0 | Crimson Mod Menu product identity covered by this edition |
| API version | 1 | The single function table obtained through CrimsonModMenu_GetApi |
| Registration ABI version | 1 | Value supplied in CrimsonModRegistration.abi_version |
| Function table | CrimsonModMenuApiV1 | 56 operations covering public mod features |

These dimensions are separate. A participating mod also has its own mod_version string. Audio, hotkeys, fonts, charts, Toasts and persistence use the same table and API version as settings and overlays.

## CrimsonModMenu_GetApi

The entry point accepts uint32_t api_version, void* out_api and uint32_t out_size, and returns int. Resolve it using CrimsonModMenuGetApiFn. Zero the destination before requesting CRIMSON_MOD_MENU_API_VERSION_1 and sizeof(CrimsonModMenuApiV1).

Success returns 1. api_version is 1 and struct_size reports the number of bytes copied. On Windows x64, the full current table is 456 bytes. The original 24 operations occupy a 200 byte prefix, which remains accepted. Shorter tables contain complete members from the start of the same table. Capacity between 200 and 456 bytes must end on an eight byte member boundary. A capacity of at least 456 bytes receives the current complete table, leaving any additional tail space unchanged.

An unsupported version, null destination, capacity below 200 bytes or incomplete member boundary returns 0 and leaves the destination unchanged. Use the result only after successful negotiation and validation. Keep all returned pointers valid by keeping the host loaded.

## Compatible table prefixes

The first 384 bytes contain 47 operations, ending with dismiss_toast. Later capabilities append in the following order. All sizes and offsets below apply to Windows x64, with standard alignment. The API version and registration ABI remain 1 throughout.

| Member | Byte offset | Size needed to include the member | Operation count |
| --- | --- | --- | --- |
| set_item_tooltip | 384 | 392 | 48 |
| show_knowledge_popup | 392 | 400 | 49 |
| set_item_radial | 400 | 408 | 50 |
| show_input_dialog | 408 | 416 | 51 |
| show_multiline_input_dialog | 416 | 424 | 52 |
| open_custom_page_ex | 424 | 432 | 53 |
| is_mod_enabled | 432 | 440 | 54 |
| set_enabled_listener | 440 | 448 | 55 |
| set_discard_callback | 448 | 456 | 56 |
| set_item_radial_options | 456 | 464 | 57 |
| set_item_radial_state | 464 | 472 | 58 |

A 408 byte host therefore supports tooltips, knowledge popups and radial item flags, while a 384 byte host does not advertise those three operations. Use the returned size and CRIMSON_API_HAS rather than assuming a product version implies a particular table length.

## Capability checks

An older host can return a shorter version 1 table. Check that the version is 1, struct_size fits the allocated destination, the size covers the base prefix and every advertised function pointer is nonnull. A member beyond struct_size is unavailable even if the destination contained an old pointer before the query. Zero initialization prevents stale values in that tail.

CRIMSON_API_HAS(api, member) checks the returned size and the member pointer before use. For example, CRIMSON_API_HAS(api, show_toast) determines whether that connection supports Toasts. All capabilities come from the same negotiation. The C++ LoadApi helper performs validation and clears output on failure; Client::Connect reuses its result for every feature.

Use a textual description when charts are unavailable, keep the mod's own saving when host persistence is unavailable, and skip optional notifications or sounds when their members are absent. A feature whose availability is essential should report the unsupported capability during initialization.

## Registration ABI

Use Windows x64 data layout and standard alignment. Set registration.abi_version to CRIMSON_MOD_SETTINGS_ABI_VERSION and registration.struct_size to sizeof(CrimsonModRegistration); the registration requires an exact structure size. Set reserved fields to zero.

The API version and registration ABI both remain 1. A shorter supported API table does not change registration fields or the meaning of an existing member.

## Loading and cleanup

The caller owns its copied table, and every function pointer is valid only while the host remains loaded. Coordinate worker calls, callbacks and cleanup with that lifetime. Stop calls before host unload and acquire a fresh table after reload. Use unregister_mod to end one mod's registration. CrimsonModMenu_Shutdown belongs to the host lifecycle and is not a mod cleanup operation.

Verify connection, capability handling, registration, settings round trips, save behavior, callback cleanup and every feature your mod uses. Keep the mod's compatibility declaration aligned with the host versions actually validated.
