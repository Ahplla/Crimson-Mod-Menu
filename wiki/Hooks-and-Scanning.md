# Hooks and Memory Scanning

Crimson Mod Menu includes an abstract PE64 memory and signature scanner paired with a host-managed multi-mod hooking engine. Mods can locate game functions and virtual tables safely across updates, install inline, export, virtual table, or scan-driven hooks, share a target through the same managed chain, and inspect multi-hook chains at runtime.

## Why use host-managed hooks

When two independent mods hook the same target address directly with raw MinHook, the second hook fails or builds fragile trampolines that break when the first mod unloads. Crimson Mod Menu owns one underlying hook per target through an atomic W^X relay chain, giving each participant a stable original pointer that survives enable, disable, priority reorder, and unload in any order.

## Abstract memory & signature scanner

All scanner operations fail closed when a module, section, pattern, function boundary, or RTTI class is missing or ambiguous.

| Operation | Purpose |
| --- | --- |
| scan_module_info | Query base address, image size, section count, and exception directory presence |
| scan_pattern | Scan executable, read-only, writable, named sections, or an address range via IDA pattern |
| scan_resolve | Resolve RIP-relative targets, rel32 branches, .pdata function ranges, calls, and immediates |
| scan_rtti_vtable | Locate a unique MSVC x64 RTTI vtable by decorated name and resolve a slot |

IDA patterns support ?? and ? byte wildcards, C? and ?C nibble wildcards, and pipe-separated alternatives (patternA | patternB). When CRIMSON_SCAN_REQUIRE_UNIQUE is set, scanning fails closed unless exactly one unique match exists.

| Resolution kind | Behavior |
| --- | --- |
| CRIMSON_RESOLVE_RIP_RELATIVE | Resolve address + instruction_size + int32 displacement at disp_offset |
| CRIMSON_RESOLVE_REL32_BRANCH | Verify expected_opcode and follow a 5-byte relative branch |
| CRIMSON_RESOLVE_CONTAINING_FUNCTION | Return the .pdata [begin, end) range containing address |
| CRIMSON_RESOLVE_FUNCTION_RANGE | Verify .pdata function start and return [begin, end) |
| CRIMSON_RESOLVE_CAPTURE_U8 through U64 | Read unsigned or signed immediate or offset at address + disp_offset |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Locate a unique signature and resolve a RIP-relative pointer in two fail-closed steps.
void* FindGlobalState(crimson::App& app) {
    CrimsonScanResult scan{};
    void* instr = app.Client().ScanUniqueCode("48 8B 05 ?? ?? ?? ?? 48 85 C0", nullptr, 0, 0, &scan);
    if (!instr) return nullptr;

    CrimsonScanResolveRequest resReq{};
    resReq.struct_size = sizeof(resReq);
    resReq.kind = CRIMSON_RESOLVE_RIP_RELATIVE;
    resReq.address = instr;
    resReq.disp_offset = 3;
    resReq.instruction_size = 7;

    CrimsonScanResolveResult res{};
    return app.Client().ScanResolve(resReq, res) ? res.resolved_address : nullptr;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void* FindGlobalStateLegacy(const crimson::Client& client) {
    return client.ScanUniqueCode("48 8B 05 ?? ?? ?? ?? 48 85 C0");
}
```

#### C API

```c
void* FindGlobalStateC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, scan_pattern)) return NULL;
    CrimsonScanRequest req = {0};
    req.struct_size = sizeof(req);
    req.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    req.pattern_ida = "48 8B 05 ?? ?? ?? ?? 48 85 C0";
    req.flags = CRIMSON_SCAN_REQUIRE_UNIQUE;
    CrimsonScanResult res = {0};
    res.struct_size = sizeof(res);
    return api->scan_pattern(&req, &res) ? res.match_address : NULL;
}
```

<!-- sdk-tabs:end -->

## Managed hook installation & ScopedHook

| Operation | Purpose |
| --- | --- |
| install_hook | Install a single inline or virtual table slot hook into the target chain |
| install_hooks | Install a batch of hooks transactionally, rolling back on any failure |
| install_export_hook | Resolve a module export by name and install a managed hook |
| install_rtti_vtable_hook | Locate an MSVC x64 RTTI vtable slot and hook it in one call |
| scan_and_install_hook | Run a CrimsonScanRequest and hook the resolved function start atomically |
| enable_hook, disable_hook | Toggle a single hook without tearing down the chain |
| set_hook_priority | Reorder relay chain at runtime (higher priority runs outermost) |
| remove_hook, remove_mod_hooks | Remove hooks and restore original bytes when the last hook leaves |

| Hook flag | Effect |
| --- | --- |
| CRIMSON_HOOK_CREATE_DISABLED | Install disabled until explicitly enabled |
| CRIMSON_HOOK_VTABLE_SLOT | Hook a virtual table pointer slot directly |
| CRIMSON_HOOK_REJECT_PREEXISTING_DETOUR | Fail closed if a non-host detour exists at entry |
| CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD | Pause automatically when the mod is disabled in the menu |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Scan, validate function-start uniqueness, and bind hook lifecycle to the mod.
using UpdateFn = void(*)(void* self, float dt);
UpdateFn g_origUpdate = nullptr;

void DetourUpdate(void* self, float dt) {
    if (g_origUpdate) g_origUpdate(self, dt);
}

bool InstallGameplayHook(crimson::App& app) {
    const CrimsonHookHandle h = app.ScanAndHook(
        "48 89 5C 24 ?? 57 48 83 EC 20",
        &DetourUpdate,
        &g_origUpdate,
        "gameplay_update");
    if (!h) {
        app.LogWarn("Signature did not resolve cleanly.", "hooks");
        return false;
    }
    return true; // Cleaned up automatically on App::Stop()
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// ScopedHook removes the managed hook automatically on scope exit if cleanup runs early.
crimson::ScopedHook InstallGameplayHookLegacy(const crimson::Mod& mod) {
    CrimsonHookHandle h = 0;
    CrimsonScanRequest scan{};
    scan.struct_size = sizeof(scan);
    scan.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    scan.pattern_ida = "48 89 5C 24 ?? 57 48 83 EC 20";
    scan.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | CRIMSON_SCAN_REQUIRE_FUNCTION_START;
    CrimsonHookRequest req{};
    req.struct_size = sizeof(req);
    req.hook_name = "gameplay_update";
    req.detour = reinterpret_cast<void*>(&DetourUpdate);
    req.original_out = reinterpret_cast<void**>(&g_origUpdate);
    req.flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD;
    h = mod.ScanAndInstallHook(scan, req);
    return crimson::ScopedHook(mod, h);
}
```

#### C API

```c
CrimsonHookHandle InstallGameplayHookC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, scan_and_install_hook)) return 0;
    CrimsonScanRequest scan = {0};
    scan.struct_size = sizeof(scan);
    scan.scope = CRIMSON_SCAN_SCOPE_EXECUTABLE;
    scan.pattern_ida = "48 89 5C 24 ?? 57 48 83 EC 20";
    scan.flags = CRIMSON_SCAN_REQUIRE_UNIQUE | CRIMSON_SCAN_REQUIRE_FUNCTION_START;

    CrimsonHookRequest hook = {0};
    hook.struct_size = sizeof(hook);
    hook.hook_name = "gameplay_update";
    hook.detour = (void*)&DetourUpdate;
    hook.original_out = (void**)&g_origUpdate;
    hook.flags = CRIMSON_HOOK_AUTO_DISABLE_WITH_MOD;
    return api->scan_and_install_hook("example_mod", &scan, &hook, NULL);
}
```

<!-- sdk-tabs:end -->

## Diagnostics & multi-hook inspection

Mods can inspect chain depth, priorities, and external pre-existing detours through get_hook_info, list_target_hooks, list_mod_hooks, inspect_target_detour, and get_hook_diagnostics.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Check whether an external hook already sits at target before installing.
bool HasExternalDetour(crimson::App& app, const void* target) {
    CrimsonDetourInfo detour{};
    return app.Client().InspectTargetDetour(target, detour) && detour.has_detour != 0;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool HasExternalDetourLegacy(const crimson::Client& client, const void* target) {
    CrimsonDetourInfo detour{};
    return client.InspectTargetDetour(target, detour) && detour.has_detour != 0;
}
```

#### C API

```c
int HasExternalDetourC(const CrimsonModMenuApiV1* api, const void* target) {
    if (!api || !CRIMSON_API_HAS(*api, inspect_target_detour)) return 0;
    CrimsonDetourInfo detour = {0};
    detour.struct_size = sizeof(detour);
    return api->inspect_target_detour(target, &detour) && detour.has_detour != 0;
}
```

<!-- sdk-tabs:end -->

## Cleanup & safety

Unregistering a mod removes all of its managed hooks cleanly. Before freeing code pages during dynamic unload, call Stop() or Unregister and confirm no thread remains inside any detour body.
