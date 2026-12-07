# Hooks and Memory Scanning

Crimson Mod Menu includes an abstract PE64 memory and signature scanner paired with a host-managed multi-mod hooking engine. Mods can locate game functions and virtual tables safely across updates, install inline, export, virtual table, or scan-driven hooks, share a target through the same managed chain, and inspect multi-hook chains at runtime.

## Why use host-managed hooks

When two independent mods hook the same target address directly with raw MinHook, the second hook fails with an already-created error or chains fragile trampolines that crash if the first mod unloads early.

Crimson Mod Menu owns one underlying hook per target address through its own hooking engine and links every mod's detour through an atomic W^X relay chain. Each mod receives a stable original function pointer that stays valid for the hook's lifetime. Mods can enable, disable, reprioritize, or remove hooks in any order while preserving other participants registered through this manager. When the official CDAL runtime is loaded, Crimson Mod Menu optionally uses CDAL's read-only inspection exports (cdal_read_original for original-byte pattern scanning and instruction resolution, plus cdal_hook_count and cdal_hook_at for multi-hook conflict diagnostics and CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR). On teardown, if the entry bytes no longer match what Crimson Mod Menu wrote or CDAL has an active hook at that target, teardown retains the relay as a pass-through instead of overwriting the newer entry jump; see [BSX Lua integration](BSX-Lua.md#native-hook-coexistence).

## Abstract memory and signature scanner

All scanner operations fail closed when a module, section, pattern, function boundary, or RTTI class is missing or ambiguous.

| Operation | Purpose |
| --- | --- |
| scan_module_info | Query base address, image size, section count, and exception directory presence for a loaded module |
| scan_pattern | Scan executable, read-only, writable, named sections, or an explicit address range using IDA patterns or raw bytes and masks |
| scan_resolve | Resolve RIP-relative addresses, relative branches, .pdata function boundaries, direct call relationships, immediate captures, and section classes |
| scan_rtti_vtable | Locate a unique MSVC x64 RTTI vtable by decorated class name and resolve a slot by index or target function |

### Pattern syntax and scan flags

IDA patterns support byte wildcards (?? or ?), nibble wildcards (C? or ?C), and pipe-separated alternatives (patternA | patternB). When CRIMSON_SCAN_REQUIRE_UNIQUE is set, the scanner accepts the first alternative with exactly one match and returns CRIMSON_SCAN_STATUS_NOT_UNIQUE if multiple matches exist.

| Flag | Effect |
| --- | --- |
| CRIMSON_SCAN_REQUIRE_UNIQUE | Fail closed unless the winning pattern matches exactly once |
| CRIMSON_SCAN_REQUIRE_FUNCTION_START | Verify the resolved address matches a .pdata function start |
| CRIMSON_SCAN_CONTAINING_FUNCTION | Resolve the .pdata function start that contains the matched instruction |

### Resolution kinds

| Kind | Behavior |
| --- | --- |
| CRIMSON_RESOLVE_RIP_RELATIVE | Read signed 32-bit displacement at disp_offset and compute address + instruction_size + disp |
| CRIMSON_RESOLVE_REL32_BRANCH | Verify expected_opcode (such as 0xE8 or 0xE9) and follow a 5-byte relative branch |
| CRIMSON_RESOLVE_CONTAINING_FUNCTION | Return the .pdata [begin, end) range containing address |
| CRIMSON_RESOLVE_FUNCTION_RANGE | Verify address is a .pdata function start and return [begin, end) |
| CRIMSON_RESOLVE_CALLS_FUNCTION | Verify the function at address contains a direct E8 call to secondary_address |
| CRIMSON_RESOLVE_CAPTURE_U8 / U16 / U32 / I32 / U64 | Safely read an unsigned or signed immediate or offset at address + disp_offset |
| CRIMSON_RESOLVE_IS_WRITABLE_DATA | Verify address lies in a writable, non-executable data section |
| CRIMSON_RESOLVE_IS_EXECUTABLE | Verify address lies in an executable code section |
| CRIMSON_RESOLVE_IS_READABLE_DATA | Verify address lies in a readable non-executable data section |
| CRIMSON_RESOLVE_IS_RTTI_LOCATOR | Verify address is a valid MSVC x64 CompleteObjectLocator inside the image |
| CRIMSON_RESOLVE_UNIQUE_POINTER_SLOT | Locate a unique writable or read-only pointer slot referencing address and report the match count in captured_value |
| CRIMSON_RESOLVE_POINTER_INDEX | Ensure the image pointer-slot index is built for subsequent readable data and slot queries |
| CRIMSON_RESOLVE_NEXT_FUNCTION | Return the next .pdata function entry at or after address |
| CRIMSON_RESOLVE_SECTION_RANGE | Return the address range and characteristics of the PE section indexed by disp_offset |
| CRIMSON_RESOLVE_RELATIVE_CALLS | Count direct E8 rel32 calls targeting address inside executable sections and .pdata function bounds, returning captured_value as the count and resolved_address when unique |

## Managed hook operations

| Operation | Purpose |
| --- | --- |
| install_hook | Install a single inline or virtual table slot hook into the target chain |
| install_hooks | Install a batch of hooks transactionally, rolling back the entire batch on any failure |
| install_export_hook | Resolve a module export by name and install a managed hook |
| install_rtti_vtable_hook | Locate an MSVC x64 RTTI vtable slot and install a multi-mod virtual table hook in one call |
| scan_and_install_hook | Run a CrimsonScanRequest and install a managed hook on the resolved address in one fail-closed call |
| enable_hook / disable_hook | Toggle a single hook without tearing down the chain |
| set_hooks_enabled | Batch enable or disable specific handles or every hook owned by the mod |
| set_hook_priority | Change execution order at runtime (higher priority runs outermost) and atomically relink |
| remove_hook / remove_mod_hooks | Remove one hook or every hook owned by a mod; restores the original target when the last hook leaves |

### Hook flags

| Flag | Effect |
| --- | --- |
| CRIMSON_HOOK_CREATE_DISABLED | Install the hook in a disabled state until enable_hook is called |
| CRIMSON_HOOK_VTABLE_SLOT | Hook a virtual table pointer slot directly for C++ virtual method detours |
| CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR | Fail closed if a non-host detour is already present at the target entry |
| CRIMSON_HOOK_ALLOW_NON_EXECUTABLE_TARGET | Allow custom non-standard targets outside committed execute pages |
| CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD | Automatically pause the hook when the player disables the mod in Crimson Mod Menu and resume it when re-enabled |

## Diagnostics and multi-hook inspection

Mods and diagnostic tools can inspect single hooks, per-target multi-mod chains, per-mod hooks, process-wide hooks, and pre-existing external detours:

| Operation | Purpose |
| --- | --- |
| get_hook_info | Return target, detour, relay trampoline, priority, flags, enabled state, chain_depth, chain_index, target_module, owner_mod_id, and hook_name |
| list_target_hooks | Enumerate every managed hook attached to a target address in execution order |
| list_mod_hooks | Enumerate hooks owned by a specific mod, or every managed hook in the process when mod_id is NULL |
| inspect_target_detour | Decode an existing entry jump (E9, EB, FF 25, mov rax jmp rax, mov r10 or r11 jmp) and report destination and module |
| get_hook_diagnostics | Return process-wide counts: total_hooks, enabled_hooks, total_targets, shared_targets, max_chain_depth, inline_targets, vtable_targets, preexisting_detour_targets, and last error stage |

## Example: scan and install a multi-mod safe hook

```cpp
#include "crimson_mod_menu.hpp"

using TargetUpdateFn = void(*)(void* self, float dt);
TargetUpdateFn g_orig_update = nullptr;
CrimsonHookHandle g_update_hook = 0;

void DetourUpdate(void* self, float dt) {
    // Call the next hook in the chain or the original function.
    g_orig_update(self, dt);
}

bool InstallUpdateHook(const crimson::Mod& mod) {
    CrimsonScanRequest scan{};
    scan.struct_size = sizeof(scan);
    scan.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    scan.pattern_ida = "48 89 5C 24 ?? 57 48 83 EC 20 0F 28 F1";
    scan.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | CRIMSON_SCAN_REQUIRE_FUNCTION_START;

    CrimsonHookRequest hook{};
    hook.struct_size = sizeof(hook);
    hook.hook_name = "gameplay_update";
    hook.detour = reinterpret_cast<void*>(&DetourUpdate);
    hook.original_out = reinterpret_cast<void**>(&g_orig_update);
    hook.priority = 0;
    hook.flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD;

    CrimsonScanResult result{};
    result.struct_size = sizeof(result);
    g_update_hook = mod.ScanAndInstallHook(scan, hook, &result);
    if (!g_update_hook) {
        mod.LogWarn("Signature did not match uniquely; feature stayed disabled", "hooks");
        return false;
    }
    mod.LogInfo("Installed managed update hook", "hooks");
    return true;
}
```

## Cleanup and safety

Calling unregister_mod automatically removes every managed hook owned by that mod. Mods that unload dynamically should still call RemoveAllHooks or Unregister before freeing detour code and ensure no threads remain inside detour bodies. On older host builds the managed helpers report the missing capability by returning a zero handle or false.
