// 文件用途：模组按键提示接口（set_mod_key_hints）的校验、覆盖与生命周期回归
// File purpose: validation, replacement and lifetime regression for the mod key-hint API (set_mod_key_hints)
#include "test_api_access.h"
#include "mod_discovery/cmm_registry.h"
#include <windows.h>
#include <cstdio>
#include <string>
#include <vector>

#define HINT_CHECK(condition) do { if (!(condition)) { std::printf("[FAIL] KeyHints: %s at %d\n", #condition, __LINE__); return 1; } } while (false)

int TestModKeyHints() {
    auto& registry = cmm::ModRegistry::Instance();
    registry.Clear();
    CrimsonModRegistration registration{};
    registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    registration.struct_size = sizeof(registration);
    registration.mod_id = "hint_test";
    registration.fallback_name = "Hint test";
    HINT_CHECK(TestApi().register_mod(&registration));

    const auto set = [&](const std::vector<CrimsonKeyHint>& hints, std::uint32_t count) {
        return TestApi().set_mod_key_hints(registration.mod_id, hints.empty() ? nullptr : hints.data(), count);
    };

    // 合法两项：键盘 + 手柄，顺序必须原样保留（绘制层按此顺序排布）
    // Two valid entries, keyboard and gamepad; the order is preserved because the drawing layer uses it
    std::vector<CrimsonKeyHint> valid{
        {"close", "Reading page", 'R', 0},
        {"switch", "Switch note", 0, XINPUT_GAMEPAD_DPAD_UP},
    };
    HINT_CHECK(set(valid, 2));
    auto stored = registry.GetModKeyHints(registration.mod_id);
    HINT_CHECK(stored.size() == 2);
    HINT_CHECK(stored[0].key == "close" && stored[0].label == "Reading page" && stored[0].keyboard_vk == 'R');
    HINT_CHECK(stored[1].key == "switch" && stored[1].keyboard_vk == 0 && stored[1].gamepad_button == XINPUT_GAMEPAD_DPAD_UP);

    // 整份替换，不与旧列表合并
    // The whole list is replaced, never merged with the previous one
    std::vector<CrimsonKeyHint> single{{"vote", "Upvote", VK_PRIOR, 0}};
    HINT_CHECK(set(single, 1));
    stored = registry.GetModKeyHints(registration.mod_id);
    HINT_CHECK(stored.size() == 1 && stored[0].key == "vote");

    // 上限八项：八项通过，九项拒绝
    // Cap of eight: eight entries pass, nine are rejected
    std::vector<std::string> eightKeys;
    eightKeys.reserve(CRIMSON_KEY_HINT_MAX_COUNT);
    for (std::uint32_t i = 0; i < CRIMSON_KEY_HINT_MAX_COUNT; ++i) eightKeys.push_back("k" + std::to_string(i));
    std::vector<CrimsonKeyHint> eight;
    for (std::uint32_t i = 0; i < CRIMSON_KEY_HINT_MAX_COUNT; ++i)
        eight.push_back({eightKeys[i].c_str(), "Label", VK_F1 + i, 0});
    HINT_CHECK(set(eight, CRIMSON_KEY_HINT_MAX_COUNT));
    HINT_CHECK(registry.GetModKeyHints(registration.mod_id).size() == CRIMSON_KEY_HINT_MAX_COUNT);
    auto nine = eight;
    nine.push_back({"k8", "Label", VK_F9, 0});
    HINT_CHECK(!set(nine, static_cast<std::uint32_t>(nine.size())));
    // 拒绝后旧列表保持不变
    // A rejected call leaves the previous list untouched
    HINT_CHECK(registry.GetModKeyHints(registration.mod_id).size() == CRIMSON_KEY_HINT_MAX_COUNT);

    const std::vector<CrimsonKeyHint> one{{"ok", "Label", 'K', 0}};
    HINT_CHECK(!TestApi().set_mod_key_hints(registration.mod_id, nullptr, 1));
    HINT_CHECK(!TestApi().set_mod_key_hints(registration.mod_id, one.data(), CRIMSON_KEY_HINT_MAX_COUNT + 1));
    HINT_CHECK(!TestApi().set_mod_key_hints("missing_mod", one.data(), 1));
    HINT_CHECK(!TestApi().set_mod_key_hints("bad id", one.data(), 1));

    // 单项字段校验
    // Single-entry field validation
    HINT_CHECK(!set({{nullptr, "Label", 'K', 0}}, 1));
    HINT_CHECK(!set({{"", "Label", 'K', 0}}, 1));
    HINT_CHECK(!set({{" leading", "Label", 'K', 0}}, 1));
    HINT_CHECK(!set({{"dup=key", "Label", 'K', 0}}, 1));
    HINT_CHECK(!set({{"nul", nullptr, 'K', 0}}, 1));
    HINT_CHECK(!set({{"nul", "", 'K', 0}}, 1));
    const std::string longLabel(CRIMSON_KEY_HINT_MAX_LABEL_BYTES + 1, 'x');
    HINT_CHECK(!set({{"long", longLabel.c_str(), 'K', 0}}, 1));
    const std::string edgeLabel(CRIMSON_KEY_HINT_MAX_LABEL_BYTES, 'x');
    HINT_CHECK(set({{"edge", edgeLabel.c_str(), 'K', 0}}, 1));
    // 至少需要一个输入，键盘码不超过 255（宿主按键表以字节存储）
    // At least one input is required and the virtual key stays within 255 (the host key table stores it as a byte)
    HINT_CHECK(!set({{"none", "Label", 0, 0}}, 1));
    HINT_CHECK(!set({{"wide", "Label", 256, 0}}, 1));
    HINT_CHECK(set({{"pad", "Label", 0, XINPUT_GAMEPAD_A}}, 1));
    HINT_CHECK(!set({{"dup", "A", 'K', 0}, {"dup", "B", 'J', 0}}, 2));
    HINT_CHECK(!set({{"a", "A", 'K', 0}, {"b", "B", 'K', 0}}, 2));
    // 手柄同键重复同样拒绝；一个键盘加一个手柄是合法组合
    // A repeated gamepad button is rejected while one keyboard plus one gamepad entry is valid
    HINT_CHECK(!set({{"a", "A", 0, XINPUT_GAMEPAD_A}, {"b", "B", 0, XINPUT_GAMEPAD_A}}, 2));
    const std::vector<CrimsonKeyHint> mixed{{"a", "A", 'K', 0}, {"b", "B", 0, XINPUT_GAMEPAD_A}};
    HINT_CHECK(set(mixed, 2));

    // 字符串按值复制：调用方的缓冲释放后提示仍然完整
    // Strings are copied by value so hints stay intact after the caller's buffers go away
    {
        std::vector<CrimsonKeyHint> temp{{"copy", "Copied label", 'C', 0}};
        HINT_CHECK(set(temp, 1));
        temp.clear();
    }
    stored = registry.GetModKeyHints(registration.mod_id);
    HINT_CHECK(stored.size() == 1 && stored[0].key == "copy" && stored[0].label == "Copied label");

    // 空列表清除全部提示
    // An empty list clears every hint
    HINT_CHECK(set({}, 0));
    HINT_CHECK(registry.GetModKeyHints(registration.mod_id).empty());
    HINT_CHECK(TestApi().set_mod_key_hints(registration.mod_id, one.data(), 1));
    HINT_CHECK(TestApi().set_mod_key_hints(registration.mod_id, nullptr, 0));
    HINT_CHECK(registry.GetModKeyHints(registration.mod_id).empty());

    // 注销后提示随模组一起消失
    // Unregistering drops the hints together with the mod
    HINT_CHECK(TestApi().set_mod_key_hints(registration.mod_id, one.data(), 1));
    HINT_CHECK(TestApi().unregister_mod(registration.mod_id));
    HINT_CHECK(registry.GetModKeyHints(registration.mod_id).empty());

    registry.Clear();
    std::printf("[PASS] TestModKeyHints\n");
    return 0;
}
