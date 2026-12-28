#pragma once

#include "cmm_ui_model.h"
#include "cmm_ui_theme.h"
#include "crimson_mod_menu_api.h"

#include <cstdint>
#include <string>
#include <vector>

// 本文件：共享控件几何布局、主题调色板导出与嵌入式控件状态声明 —— 供原生设置列表与自绘页 draw_control 共用
// This file: declares shared control geometry layout, theme palette export, and embedded control state — shared by native setting lists and custom-page draw_control.

namespace cmm::ui {

// 按行包围框与绘制选项计算右侧控件区及各子命中区（箭头、滑块轨道、按钮、排序区）
// Compute the right-side control area and sub-hitboxes (arrows, slider track, button, reorder area) from row bounds and draw options
void LayoutRowControlBounds(DisplayRow& row, std::uint32_t drawFlags = 0, float labelRatio = 0.0f);

// 将 UiTheme 原生颜色填充到公开 CrimsonThemePalette 结构
// Populate the public CrimsonThemePalette struct with UiTheme native colors
void FillThemePalette(const UiTheme& theme, CrimsonThemePalette& out);

// 自绘页面或自绘行中单帧登记的一个嵌入式控件快照
// Snapshot of a single embedded control registered during a custom page or custom row frame
struct EmbeddedControlRecord {
    std::string mod_id;
    std::string tab_key;
    std::string item_key;
    DisplayRow row{};
    std::uint32_t draw_flags = 0;
    float label_ratio = 0.0f;
};

// 嵌入式控件帧状态（由 UiController 持有并在渲染回调期间共享）
// Per-frame embedded control state (owned by UiController and shared during render callbacks)
struct EmbeddedControlSession {
    std::string focused_mod_id;
    std::string focused_tab_key;
    std::string focused_item_key;
    gfx::Rect focused_section_bounds{};
    bool has_focused_section = false;
    gfx::Rect focused_keyguide_bounds{};
    bool has_focused_keyguide = false;

    // 供本次 on_render 期间的 draw_control 返回的累积标志（按 mod+tab+item 键索引）
    // Accumulated flags returned by draw_control during on_render (keyed by mod+tab+item)
    struct PendingFlags {
        std::string mod_id;
        std::string tab_key;
        std::string item_key;
        std::uint32_t flags = 0;
    };
    std::vector<PendingFlags> pending_flags;

    // 本帧绘制期间收集的控件记录（帧末提交为下一帧输入命中的 active_controls）
    // Controls collected during this frame's render (promoted to active_controls at end of render for next frame's input)
    std::vector<EmbeddedControlRecord> staging_controls;
    std::vector<EmbeddedControlRecord> active_controls;

    struct EmbeddedKeyguideRecord {
        gfx::Rect bounds{};
        std::uint32_t keyboard_vk = 0;
        std::uint32_t gamepad_button = 0;
    };
    std::vector<EmbeddedKeyguideRecord> staging_keyguides;
    std::vector<EmbeddedKeyguideRecord> active_keyguides;
    std::vector<EmbeddedKeyguideRecord> pending_keyguide_activations;

    struct EmbeddedScrollbarRecord {
        gfx::Rect area{};
        gfx::Rect track{};
        gfx::Rect thumb{};
        float offset = 0.0f;
        float max_scroll = 0.0f;
        float thumb_h = 0.0f;
        float pending_offset = 0.0f;
        bool has_pending_offset = false;
        bool is_scroll_area = false;
    };
    std::vector<EmbeddedScrollbarRecord> staging_scrollbars;
    std::vector<EmbeddedScrollbarRecord> active_scrollbars;
    std::vector<EmbeddedScrollbarRecord> pending_scrollbar_updates;
    int dragging_scrollbar_index = -1;
    float dragging_scrollbar_grab_y = 0.0f;
    int scroll_clip_depth = 0;

    struct EmbeddedTabBarRecord {
        gfx::Rect area{};
        std::vector<gfx::Rect> tab_bounds;
        std::uint32_t active_index = 0;
        std::uint32_t pending_index = 0;
        bool has_pending_index = false;
    };
    std::vector<EmbeddedTabBarRecord> staging_tabbars;
    std::vector<EmbeddedTabBarRecord> active_tabbars;
    std::vector<EmbeddedTabBarRecord> pending_tabbar_updates;

    // 每个嵌入式页签栏实例的跨帧动画状态（与主菜单页签栏对齐）
    // Per-instance cross-frame animation state for embedded tab bars (aligned with the main menu tab bar)
    struct EmbeddedTabBarAnimState {
        gfx::Rect area{};
        std::uint32_t active_index = 0;
        std::size_t exiting_index = SIZE_MAX;
        std::uint64_t switch_start_tick = 0;
        std::uint64_t last_tick = 0;
        float hover_alpha = 0.0f;
        bool initialized = false;
    };
    std::vector<EmbeddedTabBarAnimState> tabbar_anims;

    struct EmbeddedSectionRecord {
        gfx::Rect bounds{};
    };
    std::vector<EmbeddedSectionRecord> staging_sections;
    std::vector<EmbeddedSectionRecord> active_sections;
    std::vector<EmbeddedSectionRecord> pending_section_activations;

    void ClearAll() {
        focused_mod_id.clear();
        focused_tab_key.clear();
        focused_item_key.clear();
        focused_section_bounds = {};
        has_focused_section = false;
        focused_keyguide_bounds = {};
        has_focused_keyguide = false;
        pending_flags.clear();
        staging_controls.clear();
        active_controls.clear();
        staging_keyguides.clear();
        active_keyguides.clear();
        pending_keyguide_activations.clear();
        staging_scrollbars.clear();
        active_scrollbars.clear();
        pending_scrollbar_updates.clear();
        dragging_scrollbar_index = -1;
        dragging_scrollbar_grab_y = 0.0f;
        staging_tabbars.clear();
        active_tabbars.clear();
        pending_tabbar_updates.clear();
        tabbar_anims.clear();
        staging_sections.clear();
        active_sections.clear();
        pending_section_activations.clear();
    }

    void AddPendingFlag(const std::string& modId, const std::string& tabKey, const std::string& itemKey, std::uint32_t flag) {
        for (auto& entry : pending_flags) {
            if (entry.mod_id == modId && entry.tab_key == tabKey && entry.item_key == itemKey) {
                entry.flags |= flag;
                return;
            }
        }
        pending_flags.push_back({modId, tabKey, itemKey, flag});
    }

    std::uint32_t ConsumePendingFlags(const std::string& modId, const std::string& tabKey, const std::string& itemKey) {
        for (auto it = pending_flags.begin(); it != pending_flags.end(); ++it) {
            if (it->mod_id == modId && it->tab_key == tabKey && it->item_key == itemKey) {
                const std::uint32_t flags = it->flags;
                pending_flags.erase(it);
                return flags;
            }
        }
        return 0u;
    }

    void ClearFocus() noexcept {
        focused_mod_id.clear();
        focused_tab_key.clear();
        focused_item_key.clear();
        focused_section_bounds = {};
        has_focused_section = false;
        focused_keyguide_bounds = {};
        has_focused_keyguide = false;
    }

    static bool RectMatchesApprox(const gfx::Rect& a, const gfx::Rect& b) noexcept {
        return std::fabs(a.left - b.left) <= 2.0f && std::fabs(a.top - b.top) <= 2.0f;
    }

    bool IsSectionFocused(const gfx::Rect& bounds) const noexcept {
        return has_focused_section && RectMatchesApprox(focused_section_bounds, bounds);
    }

    bool IsKeyguideFocused(const gfx::Rect& bounds) const noexcept {
        return has_focused_keyguide && RectMatchesApprox(focused_keyguide_bounds, bounds);
    }

    bool IsFocused(const std::string& modId, const std::string& tabKey, const std::string& itemKey) const noexcept {
        return !focused_item_key.empty() && focused_mod_id == modId && focused_tab_key == tabKey && focused_item_key == itemKey;
    }
};

} // namespace cmm::ui
