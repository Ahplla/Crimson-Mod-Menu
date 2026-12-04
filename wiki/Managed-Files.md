# Managed Files

Modules may keep their own files beside their settings. Every registered module owns one folder inside the CrimsonModMenu folder, which sits in the game's Bin64 folder next to the game executable and CrimsonModMenu.asi. That folder holds the module's stored settings, its managed logs, and any other file the module creates, so a player can back up or remove one module's data without touching the others.

| Item | Location |
| --- | --- |
| Module folder | Bin64\CrimsonModMenu\<mod_id> |
| Stored settings | Bin64\CrimsonModMenu\<mod_id>\<mod_id>.ini |
| Managed logs | Bin64\CrimsonModMenu\<mod_id>\<mod_id>-YYYYMMDD-HHMMSS-mmm.log |
| Module files | Bin64\CrimsonModMenu\<mod_id>\<any>.* |

The folder is named after the host file without its extension, so a host installed as CrimsonModMenu.asi owns Bin64\CrimsonModMenu. A complete example for a module whose identifier is example_mod:

| Item | Full path |
| --- | --- |
| Module folder | ...\Crimson Desert\bin64\CrimsonModMenu\example_mod |
| Stored settings | ...\Crimson Desert\bin64\CrimsonModMenu\example_mod\example_mod.ini |
| Managed logs | ...\Crimson Desert\bin64\CrimsonModMenu\example_mod\example_mod-20260214-093015-118.log |
| Module files | ...\Crimson Desert\bin64\CrimsonModMenu\example_mod\data\catalog.json |

Read the root as the folder that contains CrimsonModMenu.asi, not the folder that contains the module's own file. A module deployed into a separate ASI sub folder still writes into the host's folder, so the path follows the host installation. Move the host and its folder together, because a host in another directory starts a new tree.

## The host itself

Crimson Mod Menu appears in its own module list and keeps its files in the same layout, under the folder named after its module file:

| Item | Location |
| --- | --- |
| Host folder | Bin64\CrimsonModMenu\CrimsonModMenu |
| Host settings | Bin64\CrimsonModMenu\CrimsonModMenu\CrimsonModMenu.ini |
| Host session logs | Bin64\CrimsonModMenu\CrimsonModMenu\CrimsonModMenu-YYYYMMDD-HHMMSSZ.log |
| Crash report | Bin64\CrimsonModMenu\CrimsonModMenu\CrimsonModMenu-crash.log |

A configuration file, session logs and crash reports found beside the module are moved into this folder on the next start through the same managed import the SDK offers, and a file that already exists in the folder always wins. A file whose name is already taken stays at the old location instead of being overwritten, so nothing a player already has is lost.

## Directory and path queries

get_mod_data_dir returns the module folder in UTF-8 and creates it when missing. get_mod_file_path resolves a relative path inside that folder and returns the absolute path. Both take the module identifier, an output buffer and its capacity, and return 1 on success.

Relative paths are the only accepted form. Absolute paths, drive letters and parent segments are rejected, so a module cannot reach outside its own folder. Nested relative paths such as data\catalog.json are allowed and their intermediate folders are created on demand.

## Streaming access

file_open takes the module identifier, a relative path and a combination of CRIMSON_FILE_READ, CRIMSON_FILE_WRITE, CRIMSON_FILE_APPEND, CRIMSON_FILE_CREATE and CRIMSON_FILE_TRUNCATE. It returns a handle, or 0 when the request is invalid or the file cannot be opened.

| Operation | Behaviour |
| --- | --- |
| file_read | Reads up to the requested byte count, returns the count read or -1 |
| file_write | Writes up to the requested byte count, returns the count written or -1 |
| file_seek | Moves the position using a 64-bit offset and a standard origin |
| file_size | Returns the total size in bytes, or -1 |
| file_flush | Forces buffered content to disk, returns 1 on success |
| file_close | Releases the handle; safe to call with 0 |

Reads and writes are chunked, so a large file never has to sit in memory at once. Loop over file_read or file_write until the requested byte count is satisfied and treat a shorter result as the end of the transfer.

## Atomic replacement

file_replace swaps a finished temporary file onto its final name on the same volume. Write the new content to a temporary relative path, close the handle, then call file_replace with the temporary path and the target path. A player who closes the game during a save therefore keeps either the old file or the new one, never a half-written mixture.

file_delete removes a file and returns 1 when it is gone afterwards, including the case where it was already absent. file_exists reports whether a relative path currently exists, which is useful before deciding between a fresh write and keeping what is already there.

## Lifetime and failure handling

Keep the module folder name stable: it derives from the module identifier, so renaming the identifier later makes existing player data appear missing. Close every handle before shutting down and before replacing the file it points at, because Windows refuses to replace an open file. All operations return 0 or -1 instead of raising, so a failure can be logged and retried without unwinding the caller.

Host persistence and managed logging already use this layout. A module that only needs stored settings and rotated logs does not have to call these operations at all.

See [Logging](Logging.md) and [Host persistence](Host-Persistence.md) for the managed facilities built on the same folder.
