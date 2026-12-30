#include "core/cmm_config.h"
#include "integrations/ini_bridge/bridge.h"
#include "integrations/ini_bridge/runtime.h"
#include "mod_discovery/cmm_registry.h"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <future>
#include <thread>

#define BRIDGE_CHECK(expr) do { if (!(expr)) { std::printf("[FAIL] Bridge:%d: %s\n", __LINE__, #expr); return 1; } } while (false)

namespace {
using namespace cmm;
using namespace cmm::ini_bridge;

struct Cleanup {
    std::wstring path;
    ~Cleanup() {
        ModRegistry::Instance().Clear();
        DeleteFileW(path.c_str());
        DeleteFileW((path + L".bak").c_str());
    }
};

struct PendingQuery {
    bool removed = false;
    int calls = 0;
    bool replace = false;
    CrimsonModRegistration second{};
};

int RetireSecond(const char*, CrimsonModInfo*, void* user) {
    auto& query = *static_cast<PendingQuery*>(user);
    auto& registry = ModRegistry::Instance();
    query.removed = query.replace ? registry.RegisterMod(&query.second) : registry.UnregisterMod(query.second.mod_id);
    return 0;
}

int CountCalls(const char*, CrimsonModInfo*, void* user) {
    ++static_cast<PendingQuery*>(user)->calls;
    return 0;
}

int RemoveOtherMod(const char* const*, uint32_t, void* user) {
    auto& worker = *static_cast<std::future<bool>*>(user);
    worker = std::async(std::launch::async, [] { return ModRegistry::Instance().UnregisterMod("bridge_worker"); });
    const bool ready = worker.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
    return ready;
}
}

int TestIniBridge() {
    BRIDGE_CHECK(TestIniRetirement());
    auto& registry = ModRegistry::Instance();
    registry.Clear();
    CrimsonModRegistration reg{};
    reg.struct_size = sizeof(reg);
    reg.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    for (bool replace : {false, true}) {
        PendingQuery query;
        query.replace = replace;
        reg.mod_id = "bridge_first";
        reg.get_mod_info = RetireSecond;
        reg.user_data = &query;
        query.second = reg;
        query.second.mod_id = "bridge_second";
        query.second.get_mod_info = CountCalls;
        BRIDGE_CHECK(registry.RegisterMod(&reg));
        BRIDGE_CHECK(registry.RegisterMod(&query.second));
        registry.EnsureModListInfoLoaded("eng");
        BRIDGE_CHECK(query.removed && query.calls == 0);
        registry.Clear();
    }
    BRIDGE_CHECK(MakeModId(L"\u4e00.ini") != MakeModId(L"\u5000.ini"));
    BRIDGE_CHECK(MakeModId(L"C:\\Demo.ini") == MakeModId(L"c:/demo.ini"));
    for (const auto* ending : {"\n", "\r\n"}) {
        for (const auto* section : {"demo", "extra"}) {
            IniDocument doc, restored;
            BRIDGE_CHECK(doc.LoadFromBytes(std::string("[demo]") + ending + "first=old"));
            doc.SetValue(section, "second", "new");
            BRIDGE_CHECK(restored.LoadFromBytes(doc.SerializeBytes()));
            std::string value;
            BRIDGE_CHECK(restored.GetValue("demo", "first", value) && value == "old");
            BRIDGE_CHECK(restored.GetValue(section, "second", value) && value == "new");
        }
    }

    BridgeMod mod;
    mod.modId = "bridge_test";
    mod.plainText = true;
    wchar_t dir[MAX_PATH]{}, file[MAX_PATH]{};
    BRIDGE_CHECK(GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"ini", 0, file));
    mod.iniPath = file;
    Cleanup cleanup{file};
    auto write = [&](const char* data) { std::ofstream(std::filesystem::path(file), std::ios::binary) << data; };
    write("[demo]\nfirst=old\nsecond=original\n");
    BRIDGE_CHECK(ReloadDocument(mod));
    auto& section = mod.model.sections.emplace_back();
    section.sectionKey = "demo";
    for (const char* key : {"first", "second"}) {
        auto& item = section.items.emplace_back();
        item.itemKey = item.iniKey = key;
        item.iniSection = "demo";
    }
    reg.mod_id = mod.modId.c_str();
    reg.user_data = &mod;
    reg.get_mod_info = BridgeGetInfo;
    reg.get_tabs = BridgeGetTabs;
    reg.get_tab_content = BridgeGetContent;
    reg.on_setting_changed = BridgeSettingChanged;
    reg.on_save_config = BridgeSaveConfig;
    BRIDGE_CHECK(registry.RegisterMod(&reg));
    BRIDGE_CHECK(registry.SetDiscardCallback(reg.mod_id, BridgeDiscard, &mod));
    registry.EnsureModTabsLoaded(0, "eng");
    registry.EnsureTabContentLoaded(0, 0, "eng");
    BRIDGE_CHECK(registry.SetItemTextValue(0, 0, 0, 0, "edited"));
    BRIDGE_CHECK(registry.DiscardModChanges(0));
    registry.EnsureTabContentLoaded(0, 0, "eng");
    BRIDGE_CHECK(!registry.HasUnsavedChanges(0) && mod.pendingEdits.empty());
    BRIDGE_CHECK(registry.GetModsSnapshot()[0].tabs[0].sections[0].items[0].current_value.str_val == "old");
    BRIDGE_CHECK(registry.SetItemTextValue(0, 0, 0, 1, "changed"));
    BRIDGE_CHECK(registry.SaveMod(0));
    IniDocument disk;
    BRIDGE_CHECK(disk.LoadFromFile(file) && disk.SerializeBytes() == "[demo]\nfirst=old\nsecond=changed\n");
    write("[demo]\nfirst=external\nsecond=changed\n");
    BRIDGE_CHECK(registry.SetItemTextValue(0, 0, 0, 1, "next"));
    BRIDGE_CHECK(registry.SaveMod(0));
    BRIDGE_CHECK(disk.LoadFromFile(file) && disk.SerializeBytes() == "[demo]\nfirst=external\nsecond=next\n");
    BRIDGE_CHECK(registry.SetItemTextValue(0, 0, 0, 1, "local"));
    write("[demo]\nfirst=external\nsecond=conflict\n");
    BRIDGE_CHECK(!registry.SaveMod(0) && registry.HasUnsavedChanges(0));
    BRIDGE_CHECK(disk.LoadFromFile(file) && disk.SerializeBytes() == "[demo]\nfirst=external\nsecond=conflict\n");
    BRIDGE_CHECK(DeleteFileW(file));
    BRIDGE_CHECK(!registry.SaveMod(0) && !registry.DiscardModChanges(0));
    BRIDGE_CHECK(registry.HasUnsavedChanges(0) && mod.pendingEdits.size() == 1);
    BRIDGE_CHECK(GetFileAttributesW(file) == INVALID_FILE_ATTRIBUTES);
    reg.mod_id = "bridge_worker";
    BRIDGE_CHECK(registry.RegisterMod(&reg));
    std::future<bool> worker;
    BRIDGE_CHECK(registry.SetDiscardCallback(mod.modId, RemoveOtherMod, &worker));
    BRIDGE_CHECK(registry.DiscardModChanges(0));
    BRIDGE_CHECK(worker.get());

    write("[demo]\nfirst=external\nsecond=conflict\n");
    BRIDGE_CHECK(BridgeDiscard(nullptr, 0, &mod));
    section.items[1].hasDefault = true;
    section.items[1].defaultValue = "reset";
    BridgeResetDefaults(nullptr, &mod);
    BridgeSaveConfig(nullptr, 0, &mod);
    BRIDGE_CHECK(disk.LoadFromFile(file) && disk.SerializeBytes() == "[demo]\nfirst=external\nsecond=reset\n");

    auto& config = HostConfigStore::Instance();
    config.UpdateFollowGameFontSize(true);
    config.UpdateGameUiMinFontSize(15);
    CrimsonModMenuApiV1 api{};
    BRIDGE_CHECK(CrimsonModMenu_GetApi(1, &api, sizeof(api)) && api.get_font_size_info);
    std::atomic<bool> running{true};
    std::thread writer([&] {
        for (int i = 0; i < 50000; ++i) config.UpdateGameUiMinFontSize((i & 1) ? 15 : 24);
        running = false;
    });
    bool consistent = true;
    do {
        CrimsonFontSizeInfo info{};
        info.struct_size = sizeof(info);
        if (!api.get_font_size_info(&info) || !info.follow_game_font_size ||
            info.min_font_size != info.game_min_font_size) consistent = false;
    } while (running);
    writer.join();
    BRIDGE_CHECK(consistent);
    CrimsonOutputColorInfo color{};
    BRIDGE_CHECK(CRIMSON_API_HAS(api, get_output_color_info));
    BRIDGE_CHECK(!api.get_output_color_info(nullptr) && !api.get_output_color_info(&color));
    color.struct_size = sizeof(color);
    BRIDGE_CHECK(api.get_output_color_info(&color) && color.hdr_mode <= 2);
    std::printf("[PASS] TestIniBridge\n");
    return 0;
}
