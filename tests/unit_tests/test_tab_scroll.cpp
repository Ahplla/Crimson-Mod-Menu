#include "test_api_access.h"
#include "mod_discovery/cmm_registry.h"
#include "core/cmm_config.h"
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <limits>

#define SCROLL_CHECK(condition) do { if (!(condition)) { std::printf("[FAIL] Scroll: %s at %d\n", #condition, __LINE__); return 1; } } while (false)

int TestTabScroll() {
    auto& config = cmm::HostConfigStore::Instance();
    const auto oldPath = config.GetPath();
    const auto path = std::filesystem::current_path() / "build" / "scroll-renderer-test.ini";
    std::filesystem::create_directories(path.parent_path());
    { std::ofstream file(path); file << "[Rendering]\nRenderer=DirectComposition\n"; }
    config.SetPath(path.wstring());
    SCROLL_CHECK(config.Load().renderer == cmm::OverlayRendererMode::DirectComposition);
    config.UpdateRenderer(cmm::OverlayRendererMode::Present);
    config.RequestAsyncSave();
    SCROLL_CHECK(config.FlushPendingSave());
    SCROLL_CHECK(config.Load().renderer == cmm::OverlayRendererMode::Present);
    config.UpdateRenderer(cmm::OverlayRendererMode::DirectComposition);
    config.RequestAsyncSave();
    SCROLL_CHECK(config.FlushPendingSave());
    SCROLL_CHECK(config.Load().renderer == cmm::OverlayRendererMode::DirectComposition);
    { std::ofstream file(path); file << "[Rendering]\nRenderer=Unknown\n"; }
    SCROLL_CHECK(config.Load().renderer == cmm::OverlayRendererMode::Present);
    config.SetPath(oldPath);
    config.Load();
    std::filesystem::remove(path);
    auto& registry = cmm::ModRegistry::Instance();
    registry.Clear();
    CrimsonModRegistration registration{};
    registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    registration.struct_size = sizeof(registration);
    registration.mod_id = "scroll_test"; registration.fallback_name = "Scroll test";
    SCROLL_CHECK(TestApi().register_mod(&registration));
    const auto request = [&](CrimsonTabScrollMode mode, float offset = 0) {
        return TestApi().scroll_tab(registration.mod_id, "Logs", mode, offset);
    };
    SCROLL_CHECK(!request(CRIMSON_SCROLL_OFFSET, -1));
    SCROLL_CHECK(!request(CRIMSON_SCROLL_OFFSET, std::numeric_limits<float>::infinity()));
    SCROLL_CHECK(!request(static_cast<CrimsonTabScrollMode>(99)));
    SCROLL_CHECK(!TestApi().scroll_tab("missing", "Logs", CRIMSON_SCROLL_BOTTOM, 0));
    SCROLL_CHECK(request(CRIMSON_SCROLL_FOLLOW_BOTTOM));
    float position = 0, target = 0;
    std::uint64_t identity = 0;
    const auto layout = [&](float maximum) { registry.ResolveTabScroll(registration.mod_id, "Logs", 600, maximum, identity, position, target); };
    layout(1000);
    SCROLL_CHECK(position == 1000 && target == 1000);
    layout(1200);
    SCROLL_CHECK(position == 1200);
    // 用户向上滚动与新内容同时到达时，历史阅读位置必须优先。
    // User scrolling upward must take priority even when new content arrives simultaneously.
    target = 800; layout(1400);
    SCROLL_CHECK(target == 800);
    position = 800;
    SCROLL_CHECK(request(CRIMSON_SCROLL_FOLLOW_BOTTOM));
    layout(1600);
    SCROLL_CHECK(target == 800);
    CrimsonTabScrollState state{sizeof(state)};
    SCROLL_CHECK(TestApi().get_tab_scroll(registration.mod_id, "Logs", &state));
    SCROLL_CHECK(state.visible && !state.following && !state.at_bottom && state.viewport == 600);
    registry.ResolveTabScroll({}, {}, 0, 0, identity, position, target);
    position = target = 0; layout(1800);
    SCROLL_CHECK(target == 800);
    SCROLL_CHECK(request(CRIMSON_SCROLL_BOTTOM));
    layout(2000);
    SCROLL_CHECK(target == 2000 && position == 2000);
    layout(2200);
    SCROLL_CHECK(target == 2200);
    SCROLL_CHECK(request(CRIMSON_SCROLL_STOP_FOLLOWING));
    layout(2400);
    SCROLL_CHECK(target == 2200);
    SCROLL_CHECK(request(CRIMSON_SCROLL_OFFSET, 100));
    layout(2400);
    SCROLL_CHECK(target == 100 && position == 100);
    SCROLL_CHECK(request(CRIMSON_SCROLL_FOLLOW_BOTTOM));
    target = 2400; layout(2600);
    SCROLL_CHECK(target == 2600);
    SCROLL_CHECK(TestApi().unregister_mod(registration.mod_id));
    SCROLL_CHECK(TestApi().register_mod(&registration));
    SCROLL_CHECK(request(CRIMSON_SCROLL_FOLLOW_BOTTOM));
    position = target = 0; layout(3000);
    SCROLL_CHECK(target == 3000);
    registry.Clear();
    std::printf("[PASS] TestTabScroll\n");
    return 0;
}
