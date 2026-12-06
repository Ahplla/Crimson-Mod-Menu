Thanks for the clear feedback, the licensing confirmation, and the updates on main.

Here is where the Crimson Mod Menu bridge, hook coexistence, and example mod stand after applying your notes:

1. Bridge & damage example
- I updated the BSX.Lua.UI/5 adapter to handle 0-based COMBO and LISTBOX int_value cleanly, including the -1 unselected state (displaying a None sentinel in the menu and translating real selections back to 0-based indices for submit_action), and verified newest-value coalescing for repeated edits.
- My focused bsx.ui.mcm + game.hooks.add("on_damage", ...) example now registers and reapplies strictly on bsx.on("world_ready", ...) (so save/load resets are reapplied and startup does not emit a pre-world_ready refusal toast), with lua_api 4, changes = true, and ServerCommands=1 documented alongside the approval flow. I also checked combat_overhaul_kit as a reference.

2. Hook coexistence
- Understood on CDAL's threading and chaining guarantees; I dropped the downstream-chain proposal.
- I went with your Option 2 in Crimson Mod Menu: keeping independent entry hooks with my per-target W^X relay, optionally probing cdal.dll's read-only exports (cdal_read_original for prologue scans & instruction resolution, plus cdal_hook_count / cdal_hook_at for multi-hook diagnostics and CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR), and keeping the relay as a pass-through on remove_hook teardown whenever entry bytes changed or CDAL has an active hook at that target so a CDAL hook chained on top is never overwritten.

3. Licensing & bsx/lua/service.h
- Thank you for the express section 3 authorization. I am keeping the unmodified bsx/lua/service.h (alongside bsx.h, status.h, and the upstream LICENSE) under LicenseRef-CDAL-BSX-Source-Available-1.0 with all upstream notices intact and SHA-256 verified, while keeping my independently written bridge, interop layer, Lua SDK, and example mod under MIT and having users install official CDAL/BSX runtimes separately.

4. External menu state registration
- I saw the updated INTEROP.md and bsx/lua/service.h on main covering BSX.ExternalMenu.State/1 and bsx.ui.mouse().external_menu_open. I will keep the single-ASI bridge on the public lookup path for now, and use a companion BSX plugin when adding external-menu state registration. I am also opening a small PR adding register_external_menu / unregister_external_menu (API 4) with callback draining for safer external-menu plugin teardown.
