# Crimson Mod Menu BSX Lua preview validation

Local preview reviewed on 2026-12-06. The independent adapter is compiled into CrimsonModMenu.asi and communicates through the existing Crimson Mod Menu registration API and official BSX services.

## Dependencies

The unmodified upstream build declarations are pinned to CDAL revision a06ccf7725ea8a900046f446412fb6ee234ea5d6 and vendored under third_party/cdal with SHA-256 verification and the original upstream LICENSE intact, including bsx/lua/service.h under express section 3 authorization from the CDAL and BSX author. No upstream runtime is included in the staged Lua example or build outputs.

The official CDAL SDK v0.8.1 archive used for Lua tests has SHA-256 e5187025669067ca21b937235cb2f270df916ab0f92c83c1f6a0a7b0c7925505. The runner is bsx-lua-run.exe from that archive.

## Reproduction

1. Run scripts/build.ps1 to compile the ASI, native sample, main tests and adapter tests, run native tests and stage the Lua example.
2. Run scripts/test-bsx-lua.ps1 with -Runner pointing to the official runner. It uses --mock-world, --seconds 1, --fast and --no-save.
3. Review the separate game test procedure in the damage example README before testing in a real game.

Adapter tests exercise HUD filtering, complete listbox options, 0-based combo and listbox indices with -1 unselected sentinel handling, newest-value edit coalescing, stable menu identities, copied queued strings, rejection of stale panel and list versions, shared menu and wheel value restoration, explicit wheel entry policy, atomic settings-service success and refusal, ABI version and size checks, provider loss, cleanup, many panels and oversized lists.

Managed hook and scanner tests exercise host-owned hook installation combined with optional read-only cdal.dll inspection (cdal_hook_count, cdal_hook_at, and cdal_read_original), CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR enforcement, pass-through teardown protection, and original prologue scanning across patched bytes.

Lua tests exercise invalid INI values, numeric bounds, NaN, type validation, duplicate keys, text limits, one reused damage hook, disable, reset, save, exception reporting and cleanup. The damage example uses a real BSX Lua host with a simulated world and registers or reapplies its participant on world_ready. It does not prove that a particular game damage structure is correct.

About license generation was checked byte for byte against Licenses.txt, including the full CDAL and BSX source-available license.

## Remaining integration work

Real-game damage calculations, native service discovery, BSX Overlay input coexistence and native teardown have not been validated. The game installation inspected during development contains CDAL but does not have this preview and BSX installed together. No preview was deployed to that installation.

BSX.ExternalMenu.State/1 registration and BSX.Lua.Console/1 access require a BSX plugin and are absent from the single-ASI preview. Arbitrary native BSX.Lua.dll hot unload is unsupported. Scripts can use their ordinary BSX reload lifecycle.

Crimson Mod Menu keeps its independent entry hooks with pass-through teardown protection, and uses optional read-only cdal.dll probing (cdal_read_original, cdal_hook_count, cdal_hook_at) for original-byte scans and multi-hook conflict diagnostics.
