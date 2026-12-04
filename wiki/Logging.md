# Managed Logging

Crimson Mod Menu provides a host-managed logging directory for every mod, matching the host's own timestamped log format and automatic file rotation. A mod calls a single logging function and lets the host create directories, format lines, rotate old files, write asynchronously off the game thread, and close handles cleanly on unregister or shutdown.

## Storage location and format

Managed mod logs live under the host managed log folder, organized into one subfolder per mod_id:

```text
CrimsonModMenu.logs/<mod_id>/<mod_id>-YYYYMMDD-HHMMSS-mmm.log
```

Every line uses the same UTC timestamp and level layout as the host log:

```text
[2026-12-04T14:30:12.418Z] [INFO] Mod initialized
[2026-12-04T14:30:12.420Z] [WARN] [scanner] Optional target skipped
```

When a mod passes a non-empty category string, the host inserts it in brackets after the log level. Embedded line breaks in messages are normalized so each entry stays on a single line.

## Default behavior and custom retention

A mod does not need to configure logging before writing its first message. Calling log_mod_message directly creates the mod's session log file using the defaults:

| Setting | Default value | Allowed range |
| --- | --- | --- |
| max_files | 5 | 1 to 100 (0 selects default 5) |
| min_level | CRIMSON_LOG_TRACE | CRIMSON_LOG_TRACE to CRIMSON_LOG_ERROR |
| flags | CRIMSON_MOD_LOG_DEFAULT | Bitmask of CrimsonModLogFlags |

To customize retention or filtering, call configure_mod_log with a CrimsonModLogConfig structure before or after writing messages. Lowering max_files immediately prunes older log files beyond the new limit.

## Public C operations

| Operation | Purpose |
| --- | --- |
| configure_mod_log | Set retention count, minimum log level, and flags for mod_id |
| log_mod_message | Enqueue a formatted log line for mod_id with level, optional category, and UTF-8 message |
| flush_mod_log | Synchronously flush queued lines for mod_id to disk |
| copy_mod_log_path | Copy the active UTF-8 log file path into a caller buffer, returning required bytes including terminator |

## Log levels and flags

| Enum value | Meaning |
| --- | --- |
| CRIMSON_LOG_TRACE | Detailed diagnostic trace |
| CRIMSON_LOG_DEBUG | Debug details |
| CRIMSON_LOG_INFO | Standard lifecycle and status events |
| CRIMSON_LOG_WARN | Recoverable issues or fallback behavior |
| CRIMSON_LOG_ERROR | Failures that disabled a feature or operation |
| CRIMSON_MOD_LOG_MIRROR_HOST | Echo entries to the host log in addition to the mod log |
| CRIMSON_MOD_LOG_FLUSH_IMMEDIATELY | Flush the OS file buffer after each written entry |

## Example usage

```cpp
#include "crimson_mod_menu.hpp"

void InitLogging(const crimson::Mod& mod) {
    // Keep 5 log files by default, or customize retention (for example 8 files).
    mod.ConfigureLog(5, CRIMSON_LOG_INFO);
    mod.LogInfo("Initialized mod services", "lifecycle");
    mod.LogWarn("Optional target not found, running in safe mode", "scanner");
}

void ShutdownLogging(const crimson::Mod& mod) {
    mod.LogInfo("Shutting down mod", "lifecycle");
    mod.FlushLog();
    // Unregistering the mod automatically flushes and closes its managed log handle.
}
```

## Safety and threading

log_mod_message enqueues formatted lines onto a bounded host background writer so calls from render, input, or gameplay callbacks never block on disk I/O. Avoid calling flush_mod_log from hot frame callbacks; reserve it for initialization milestones, crash boundaries, or shutdown.

## Host session logs and crash capture

Alongside per-mod logs under CrimsonModMenu.logs, Crimson Mod Menu maintains its own rotated session logs and a dedicated crash capture log next to CrimsonModMenu.asi:

| File | Purpose |
| --- | --- |
| CrimsonModMenu-YYYYMMDD-HHMMSS-mmm.log | Host session log (automatically rotated, keeping the 5 most recent sessions) |
| CrimsonModMenu-crash.log | Crash diagnostic report written when an unhandled exception or fatal fault occurs |

Each crash report records the UTC timestamp, exception type (distinguishing real unhandled crashes tagged Crash from handled first-chance exceptions tagged FirstChance), exception code, faulting address formatted as module+RVA, thread identifier, and register context so mod authors and players can pinpoint which module faulted.

When reporting a crash or investigating a mod conflict, attach both the newest host session log, CrimsonModMenu-crash.log, and the affected mod's latest file from CrimsonModMenu.logs.
