// 验证外部配置的已保存状态恢复、未加载页签、托管隔离、失败与注销同步。
// Verify saved-state restoration for external configs, unloaded tabs, managed isolation, failures and unregister synchronization.
#include "crimson_mod_menu.hpp"
#include "mod_discovery/cmm_registry.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#define DISCARD_CHECK(x) do { if (!(x)) { std::printf("[FAIL] Discard:%d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {
struct State {
    std::array<int, 3> working{10, 20, 30}, saved{10, 20, 30};
    std::vector<std::string> discarded, exported;
    int calls = 0;
    bool fail = false, raise = false, nestedRejected = false, unregister = false;
    std::thread::id thread;
};
int Tab(const char* key) { return std::strcmp(key, "first") == 0 ? 0 : std::strcmp(key, "unloaded") == 0 ? 1 : 2; }
int Restore(const char* const* tabs, uint32_t count, void* user) {
    auto& s = *static_cast<State*>(user);
    ++s.calls;
    s.thread = std::this_thread::get_id();
    if (s.raise) RaiseException(EXCEPTION_ACCESS_VIOLATION, 0, 0, nullptr);
    if (s.fail) return 0;
    auto& registry = cmm::ModRegistry::Instance();
    s.nestedRejected = !registry.DiscardModChanges(0, "discard_test");
    s.discarded.clear();
    for (uint32_t i = 0; i < count; ++i) {
        s.discarded.emplace_back(tabs[i]);
        s.working[Tab(tabs[i])] = s.saved[Tab(tabs[i])];
    }
    if (s.unregister) registry.UnregisterMod("discard_test");
    return 1;
}
}

int TestDiscardChanges() {
    using namespace cmm;
    auto& registry = ModRegistry::Instance();
    registry.Clear();
    crimson::Client client;
    DISCARD_CHECK(client.Connect());
    crimson::Mod mod(client, "discard_test");
    State state;
    CrimsonModRegistration reg{};
    reg.user_data = &state;
    reg.get_tabs = [](const char*, CrimsonModTabList* out, void*) -> int {
        static const CrimsonModTabDescriptor tabs[]{{"first", "First"}, {"unloaded", "Unloaded"}, {"managed", "Managed"}};
        out->tabs = tabs; out->tab_count = 3; return 1;
    };
    reg.get_tab_content = [](const char* tab, const char*, CrimsonModTabContent* out, void* user) -> int {
        static thread_local CrimsonModSettingItem item;
        static thread_local CrimsonModSection section;
        item = crimson::Number("value", "Value", 0, 0, 100, 1, true);
        item.current_value = crimson::Value(static_cast<State*>(user)->working[Tab(tab)]);
        section = {"values", "Values", &item, 1}; out->sections = &section; out->section_count = 1; return 1;
    };
    reg.on_setting_changed = [](const char* tab, const char*, const CrimsonSettingValue* value, void* user) {
        static_cast<State*>(user)->working[Tab(tab)] = value->int_val;
    };
    reg.reset_defaults = [](const char* tab, void* user) {
        auto& values = static_cast<State*>(user)->working;
        if (tab) values[Tab(tab)] = 0; else values.fill(0);
    };
    reg.on_save_config = [](const CrimsonModConfigEntry* entries, uint32_t count, void* user) {
        auto& s = *static_cast<State*>(user);
        s.exported.clear();
        for (uint32_t i = 0; i < count; ++i) {
            s.exported.emplace_back(entries[i].tab_key);
            s.working[Tab(entries[i].tab_key)] = entries[i].value.int_val;
        }
        // 全局重置影响未加载页签，保存使用完整工作状态，并保留自行管理页签的已保存值。
        // Global reset affects unloaded tabs; save complete working state while preserving the managed tab's saved value.
        s.saved[0] = s.working[0]; s.saved[1] = s.working[1];
    };
    DISCARD_CHECK(!client.Api().set_discard_callback(nullptr, &Restore, &state));
    DISCARD_CHECK(!mod.SetDiscardCallback(&Restore, &state));
    DISCARD_CHECK(mod.Register(reg) && mod.SetTabManaged("managed", true));
    DISCARD_CHECK(mod.SetDiscardCallback(&Restore, &state));
    registry.EnsureModTabsLoaded(0, "eng");
    registry.EnsureTabContentLoaded(0, 0, "eng");
    registry.EnsureTabContentLoaded(0, 2, "eng");
    auto change = [&](const char* tab, int value) { return registry.ApplySettingChange("discard_test", tab, "value", OwnedSettingValue::FromC(crimson::Value(value))); };
    DISCARD_CHECK(change("first", 11) && change("managed", 31));
    DISCARD_CHECK(registry.DiscardModChanges(0, "discard_test"));
    DISCARD_CHECK(state.working == (std::array<int,3>{10,20,31}) && state.nestedRejected);
    DISCARD_CHECK(state.discarded == (std::vector<std::string>{"first","unloaded"}));
    DISCARD_CHECK(state.thread == std::this_thread::get_id() && !registry.HasUnsavedChanges(0));
    DISCARD_CHECK(registry.DiscardModChanges(0) && state.calls == 1);
    registry.EnsureTabContentLoaded(0, 0, "eng");
    DISCARD_CHECK(change("first", 12));
    state.fail = true;
    DISCARD_CHECK(!registry.DiscardModChanges(0) && registry.HasUnsavedChanges(0) && state.working[0] == 12);
    state.fail = false; state.raise = true;
    DISCARD_CHECK(!registry.DiscardModChanges(0) && registry.HasUnsavedChanges(0));
    state.raise = false;
    DISCARD_CHECK(registry.DiscardModChanges(0));
    registry.EnsureTabContentLoaded(0, 0, "eng");
    DISCARD_CHECK(registry.ResetToDefaults(0, -1) && state.working == (std::array<int,3>{0,0,31}));
    DISCARD_CHECK(registry.DiscardModChanges(0) && state.working == (std::array<int,3>{10,20,31}));
    registry.EnsureTabContentLoaded(0, 0, "eng");
    DISCARD_CHECK(registry.ResetToDefaults(0, -1) && registry.SaveMod(0));
    DISCARD_CHECK(state.exported == (std::vector<std::string>{"first"}) && state.saved == (std::array<int,3>{0,0,30}));
    DISCARD_CHECK(change("first", 13) && registry.DiscardModChanges(0) && state.working[0] == 0);
    registry.EnsureTabContentLoaded(0, 0, "eng");
    DISCARD_CHECK(mod.SetDiscardCallback(nullptr) && change("first", 14));
    const int previousCalls = state.calls;
    DISCARD_CHECK(registry.DiscardModChanges(0) && state.calls == previousCalls && state.working[0] == 14);
    registry.EnsureTabContentLoaded(0, 0, "eng");
    DISCARD_CHECK(mod.SetDiscardCallback(&Restore, &state) && change("first", 15));
    state.unregister = true;
    DISCARD_CHECK(!registry.DiscardModChanges(0) && !mod.Unregister());
    state.unregister = false;
    DISCARD_CHECK(mod.Register(reg));
    registry.EnsureModTabsLoaded(0, "eng"); registry.EnsureTabContentLoaded(0, 0, "eng");
    DISCARD_CHECK(change("first", 16));
    struct Blocking { std::atomic<bool> entered{false}, release{false}; } blocking;
    DISCARD_CHECK(mod.SetDiscardCallback([](const char* const*, uint32_t, void* user) -> int {
        auto& b = *static_cast<Blocking*>(user); b.entered = true;
        while (!b.release.load()) std::this_thread::yield();
        return 1;
    }, &blocking));
    bool discarded = false;
    std::thread dispatch([&] { discarded = registry.DiscardModChanges(0); });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!blocking.entered.load() && std::chrono::steady_clock::now() < deadline) std::this_thread::yield();
    std::atomic<bool> started{false}, removed{false};
    std::thread remove([&] { started = true; removed = mod.Unregister(); });
    while (!started.load()) std::this_thread::yield();
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const bool waited = !removed.load();
    blocking.release = true; dispatch.join(); remove.join();
    DISCARD_CHECK(blocking.entered && waited && discarded && removed);
    registry.Clear();
    std::printf("[PASS] TestDiscardChanges\n");
    return 0;
}
