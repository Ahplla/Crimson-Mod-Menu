# Crimson Mod Menu BSX Lua preview validation

Local preview reviewed on 2026-12-05. The independent adapter is compiled into CrimsonModMenu.asi and communicates through the existing Crimson Mod Menu registration API and official BSX services.

## Dependencies

The interface declarations are pinned to CDAL revision a06ccf7725ea8a900046f446412fb6ee234ea5d6. Official declarations are downloaded unchanged into ignored build storage and checked against SHA-256 digests. No upstream runtime is included in the staged Lua example.

The official CDAL SDK v0.8.1 archive used for Lua tests has SHA-256 e5187025669067ca21b937235cb2f270df916ab0f92c83c1f6a0a7b0c7925505. The runner is bsx-lua-run.exe from that archive.

## Reproduction

1. Run scripts/build.ps1 to compile the ASI, native sample, main tests and adapter tests, run native tests and stage the Lua example.
2. Run scripts/test-bsx-lua.ps1 with -Runner pointing to the official runner. It uses --mock-world, --seconds 1, --fast and --no-save.
3. Review the separate game test procedure in the damage example README before testing in a real game.

Adapter tests exercise HUD filtering, complete listbox options, stable menu identities, copied queued strings, rejection of stale panel and list versions, atomic settings-service success and refusal, ABI version and size checks, provider loss, cleanup, many panels and oversized lists.

Lua tests exercise invalid INI values, numeric bounds, NaN, type validation, duplicate keys, text limits, one reused damage hook, disable, reset, save, exception reporting and cleanup. The damage example successfully applies its participant after WORLD_READY in the simulated world.

About license generation was checked byte for byte against Licenses.txt, including the full CDAL and BSX source-available license.

## Remaining integration work

Real-game damage calculations, native service discovery, BSX Overlay input coexistence and native teardown have not been validated. The game installation inspected during development contains CDAL but does not have this preview and BSX installed together. No preview was deployed to that installation.

BSX.ExternalMenu.State/1 registration and BSX.Lua.Console/1 access require a BSX plugin and are absent from the single-ASI preview. Arbitrary native BSX.Lua.dll hot unload is unsupported. Scripts can use their ordinary BSX reload lifecycle.

Crimson Mod Menu continues owning its own native entry hooks. A CDAL downstream attachment and detach protocol still requires upstream agreement and an actual API. The current CDAL hook-installation API is not treated as such a protocol.

A permission question about redistributing bsx/lua/service.h is included in a prepared local author reply, which has not been sent. Current work downloads declarations only for local compilation and does not package that header. Official runtime redistribution remains outside this preview.
