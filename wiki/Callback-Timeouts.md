# Callback timeouts & fault recovery

The menu monitors the elapsed time of callbacks it invokes. The default limit is 2000 milliseconds per call. Configure Safety, CallbackTimeoutMs in CrimsonModMenu.ini, then restart the game. Values from 100 through 60000 are accepted; 0 disables monitoring. Invalid values use the default. A timed-out call no longer silences a mod: the host keeps invoking it and stops only after 5 timed-out calls.

## Observable behavior

| Situation | Result |
| --- | --- |
| A callback completes within the limit | Normal callback behavior continues |
| A callback reaches the limit while still running | A session log entry identifies the mod, callback, thread, elapsed time, limit, and how many of the 5 timed-out calls have occurred; the mod keeps receiving callbacks |
| The same mod times out again | Each timed-out call counts toward the total of 5, and the first timeout is included; the later calls still run |
| A call keeps running past its limit | Each further multiple of the limit writes another thread stack dump for that thread, up to 5 dumps per call, while the mod keeps receiving callbacks |
| A mod reaches 5 timed-out calls | The log entry adds the timeout-limit notice, a thread stack dump is written, and later callbacks for that mod are skipped |
| A timed out query or input callback eventually returns | The result of that call is treated as unsuccessful; the next call is still made while fewer than 5 calls have timed out |
| A save callback times out or is skipped after reaching 5 timed-out calls | Saving reports failure and the pending changes state remains |
| The same mod registers again during the session | Its callbacks stay skipped only if 5 timed-out calls were already reached |
| The game restarts | The timeout counter and the skipped state are cleared |

The limit applies to metadata and settings queries, settings events, item handlers, custom rows, custom pages, overlay drawing, and dialog results. Detection checks active callbacks approximately every 50 milliseconds and checks elapsed time when a callback returns. Scheduling delays can increase detection latency. Callbacks continue to run on their original calling thread.

A running callback must return on its own. An infinite loop or blocked operation can keep its calling thread stalled after the timeout is reported. Already running callbacks can still change mod or game state. Callback results and side effects completed before a timeout are separate from the decision to skip future calls.

## Recover from a timeout

1. Open the latest CrimsonModMenu session log and find the Mod callback timeout entries.
2. Identify the mod and callback named in those entries. If the game remains stalled, close it before continuing.
3. Update or disable the affected mod, then restart the game. A larger timeout is appropriate only when the mod performs a known finite operation that legitimately needs more time.
4. Reproduce the action and check the next session log. For a mod you maintain, move lengthy work out of drawing and input callbacks and keep callback data valid for its documented lifetime. Raise CallbackTimeoutMs only when every call of that mod legitimately needs longer than the current limit.

## Other faults

Exception handling at a menu callback boundary can report failures and provide fallback results. Faults in a mod's own hooks or worker tasks occur outside that boundary. Crash diagnostics report such faults and allow normal exception processing to continue. A callback timeout cannot repair memory corruption or prevent a fault that appears later.

See [Configuration](Configuration.md) for the complete host configuration and [Registration](Registration.md) for callback lifetime requirements.
