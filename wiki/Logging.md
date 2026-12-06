# Managed Logging

Crimson Mod Menu provides a host-managed logging directory for every mod, matching the host's own timestamped log format and automatic file rotation. A mod calls a single logging function and lets the host create directories, format lines, rotate old files, write asynchronously off the game thread, and close handles cleanly on unregister or shutdown.

## Storage location and format

Managed mod logs live under the host managed log folder, which sits in the game's Bin64 folder inside CrimsonModMenu, organized into one subfolder per mod_id:

```text
Bin64\CrimsonModMenu\<mod_id>\<mod_id>-YYYYMMDD-HHMMSS-mmm.log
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

## Performance diagnostics in the host log

With [Diagnostics Performance](Configuration.md) enabled, the host appends one aggregated summary per window to its session log, one memory and utilisation sample, and one line per overlay layer that ran in that window:

```text
[2026-12-04T14:31:00.002Z] [INFO] diag_window reason=period period_s=60 presented=7401 frames=7401 avg_fps=123.4 min_fps=96.1 max_fps=144.0 avg_ms=8.10 max_ms=10.41 overlays=2
[2026-12-04T14:31:00.002Z] [INFO] diag_usage reason=period ram_mib=14820 vram_mib=9260 game_ram_mib=9312 game_vram_mib=8744 cpu_pct=41.2 gpu_pct=97.0 game_cpu_pct=23.5 game_gpu_pct=81.0
[2026-12-04T14:31:00.002Z] [INFO] diag_overlay mod=CrimsonRoute layer=map calls=7401 last_ms=0.412 min_ms=0.180 p50_ms=0.290 p95_ms=0.640 max_ms=3.900
```

reason is period for a scheduled window. presented is the last presented frame index, frames counts the sampled frames, avg_fps, min_fps, max_fps, avg_ms, and max_ms describe the same window, and overlays counts the layers reported on the following lines. Each diag_overlay line names the mod and layer and reports callback count with last, minimum, median, p95, and maximum callback time in milliseconds.

The diag_usage line records a sample point rather than a window average: ram_mib and vram_mib are machine-wide usage, game_ram_mib and game_vram_mib are the game process's own share, cpu_pct and gpu_pct are machine-wide utilisation, and game_cpu_pct and game_gpu_pct are the game process's share, expressed on the same scale as the machine-wide percentage. Any unreadable percentage is written as -1.0. Static values such as the adapter name or installed memory sizes are never logged. While the Diagnostics page is open, the same readings are plotted once per second on its memory and utilisation curves.

These lines only appear while performance diagnostics are enabled, and the window resets after each summary so consecutive lines never overlap. No mod settings, file contents, or personal data are recorded.

## Host session logs and crash capture

Alongside per-mod logs inside CrimsonModMenu\<mod_id>, Crimson Mod Menu keeps its own rotated session logs and a dedicated crash capture log in Bin64\CrimsonModMenu\CrimsonModMenu:

| File | Purpose |
| --- | --- |
| CrimsonModMenu-YYYYMMDD-HHMMSSZ.log | Host session log (automatically rotated, keeping the 5 most recent sessions) |
| CrimsonModMenu-crash.log | Crash diagnostic report written when an unhandled exception or fatal fault occurs |

Session logs and the crash report that an earlier build left beside CrimsonModMenu.asi are moved into this folder on the next start. An existing file in the folder is never overwritten, so a log with the same name stays where it was.

Each crash report records the UTC timestamp, exception type (distinguishing real unhandled crashes tagged Crash from handled first-chance exceptions tagged FirstChance), exception code, faulting address formatted as module+RVA, thread identifier, and register context so mod authors and players can pinpoint which module faulted.

When reporting a crash or investigating a mod conflict, attach both the newest host session log, CrimsonModMenu-crash.log, and the affected mod's latest file from Bin64\CrimsonModMenu\<mod_id>.
