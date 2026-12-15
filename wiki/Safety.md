# Safe API Integration

An in process mod shares the game's address space and threads. A stale pointer, invalid ABI call, or teardown race can crash the game. A blocking callback can interrupt frame delivery. Mods built with crimson::App, crimson::Setting, crimson::ModRunner, crimson::OwnedFont, crimson::ManagedFile, crimson::IniDocument, and crimson::ScopedHook inherit automatic lifetime management, callback exception containment, active-callback draining on Stop(), thread-safe value storage, and bounds clamping. Integrations using crimson::Client, crimson::Mod, or CrimsonModMenuApiV1 directly should apply each pattern below explicitly.

## Callback data lifetime

Returning pointers to local arrays or temporary strings creates dangling pointers when a callback returns. Copying a raw CrimsonModConfigEntry copies its char pointers without owning the string bytes. Keep query storage alive until consumed, and convert config entries to owned strings before passing them to worker threads.

Page and overlay callbacks run from render snapshots, so a pod that frees callback state the moment a dialog closes, a page switches or a layer is removed still leaves one snapshot holding a stale pointer. open_custom_page_owned and set_overlay_layer_owned solve that with CrimsonCallbackLifetime. The host retains one reference when it accepts the page or layer and releases it after the last snapshot or queued callback that still refers to the state finished. The page exit callback runs once between those two events, and a layer that was removed is skipped by every later frame.

Two hazards remain. First, an ownerless integration loses that protection, so keep the state alive on your own until unregister returned. Second, a stop that returns failure means callbacks or hook removals are still finishing, and unloading the module at that point executes freed code. Use the stop result, retry when it reports failure, and unload only after a successful stop. The current App implementation exposes that result as TryStop; Stop remains available when the caller cannot react to a failure.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// App::OnSaveEntries delivers deep-copied OwnedConfigEntry records safe to move to workers.
void QueueSaveEntriesSafely(crimson::App& app) {
    app.OnSaveEntries([](std::vector<crimson::OwnedConfigEntry> entries) {
        // Every entry owns entry.tab, entry.item, and entry.text as std::string.
        for (const auto& entry : entries) {
            (void)entry;
        }
    });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// Convert raw CrimsonModConfigEntry records to self-contained OwnedConfigEntry objects before queueing.
std::vector<crimson::OwnedConfigEntry> CloneEntriesLegacy(const CrimsonModConfigEntry* entries, uint32_t count) {
    std::vector<crimson::OwnedConfigEntry> out;
    out.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        out.push_back(crimson::OwnedConfigEntry::FromC(entries[i]));
    }
    return out;
}
```

#### C API

```c
// Copy keys and string values out of borrowed CrimsonModConfigEntry descriptors before returning.
void CloneEntryStringsC(const CrimsonModConfigEntry* entry, char* tab_dst, char* item_dst, size_t cap) {
    if (!entry || !tab_dst || !item_dst || cap == 0) return;
    snprintf(tab_dst, cap, "%s", entry->tab_key ? entry->tab_key : "");
    snprintf(item_dst, cap, "%s", entry->item_key ? entry->item_key : "");
}
```

<!-- sdk-tabs:end -->

## Loader callbacks & shutdown coordination

Registration, thread joins, graphics setup, and waiting inside DllMain can deadlock under the Windows loader lock. Immediately freeing callback state while another thread is inside a host callback causes use-after-free crashes. Start background setup on a worker with module reference holding, signal shutdown cleanly, and unregister and drain active callbacks before releasing state.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// ModRunner holds a module reference across the background worker and signals stop safely from DllMain.
crimson::ModRunner g_runner;
crimson::App g_app("example_mod", "Example Mod");

void WorkerMain(const std::atomic<bool>& stopRequested) {
    crimson::Client client;
    if (!crimson::WaitForHost(nullptr, crimson::kHostWaitDefault, &stopRequested)) return;
    if (!g_app.Start()) return;
    while (!stopRequested.load(std::memory_order_acquire)) {
        Sleep(100);
    }
    // Stop() unregisters, removes managed hooks, and drains all active callbacks safely.
    g_app.Stop();
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) return g_runner.Attach(module, &WorkerMain) ? TRUE : FALSE;
    if (reason == DLL_PROCESS_DETACH) g_runner.Detach(reserved);
    return TRUE;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// Guard every raw callback boundary against exceptions and unregister before destroying state.
void ShutdownLegacy(crimson::Mod& mod, std::atomic<bool>& workersStopped) {
    workersStopped.store(true, std::memory_order_release);
    mod.Unregister();
}
```

#### C API

```c
// Remove listeners and hooks or unregister before freeing mod callback state.
void ShutdownModC(const CrimsonModMenuApiV1* api) {
    if (api && api->unregister_mod) {
        api->unregister_mod("example_mod");
    }
}
```

<!-- sdk-tabs:end -->

## Callback timeouts

The host detects callbacks exceeding its configured time limit, keeps calling the mod, and stops only after 5 timed-out calls during the session. Keep callbacks short and offload disk or network work to worker threads. See [Callback timeouts](Callback-Timeouts.md).

## Render thread requirements

Create, read, draw, focus, and destroy text editors strictly inside host render callbacks. Never cache a frame's ID2D1RenderTarget beyond the callback that supplied it, and restore modified render target state before returning.

## Concurrent state

An atomic flag protects only that flag, not adjacent std::string or vector fields. In the Latest C++ SDK, crimson::Setting<T> handles synchronization automatically across bool, int, float, std::string, and CrimsonColorRGBA. When using manual locks, release mod mutexes before calling back into the host to avoid lock-order inversions with render-thread callbacks.

## ABI & exception boundaries

Client::Connect checks ABI version, struct_size, and every function table entry. Keep C++ exceptions contained inside the mod at every callback boundary. crimson::App wraps every registered callback automatically and records any caught exception via HasCallbackError and LastCallbackError; legacy C++ registrations can wrap callbacks with crimson::GuardQuery and crimson::GuardEvent.

## Persistence & COM ownership

Write updated configuration files to a temporary path in the same folder, verify writes and flush, then atomically replace the destination. Release only owned COM references acquired from copy_game_font (or use crimson::OwnedFont), never borrowed font_collection pointers in render contexts.

## Duplicate side effects

One button can trigger activation, a button callback, and an independent item handler. Bind a gameplay action to one handler only.

## Validation checklist

1. Connect outside DllMain and test delayed host startup.
2. Exercise language switching, tab refreshes, Save, Reset, and Discard.
3. Verify settings edited on one tab do not discard settings on unloaded tabs.
4. Test unload and shutdown while dialogs, overlays, or background workers are active.
