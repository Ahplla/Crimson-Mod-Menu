// 轮盘快捷菜单：状态机（层级、分页、方向选择）、通过注册表应用修改，以及沿用菜单主题的轮盘绘制。
// Radial quick menu: state machine (levels, pages, direction selection), applying changes through the registry, and wheel rendering with the menu theme.
#include "cmm_radial_menu.h"
#include "cmm_ui_controller.h"
#include "cmm_ui_widgets.h"
#include "cmm_ui_native_opacity.h"
#include "../cmm_font_loader.h"
#include "../cmm_overlay.h"
#include "../cmm_overlay_assets.h"
#include "../../bridge/cmm_i18n.h"
#include "../../core/cmm_config.h"
#include "audio/cmm_ui_audio.h"
#include "crimson_mod_menu_api.h"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <numbers>

namespace cmm::ui {

namespace {

constexpr float kTwoPi = 2.0f * std::numbers::pi_v<float>;

// 宿主自身的模组标识，与完整菜单一致置顶。
// The host's own mod id, pinned first like in the full menu.
constexpr const char* kHostModId = "CDModMenu";

std::string DisplayName(const RegisteredMod& mod) {
    if (!mod.mod_name.empty()) return mod.mod_name;
    if (!mod.fallback_name.empty()) return mod.fallback_name;
    return mod.mod_id;
}

// [GameCSS] itemquickslotview2.css:331-332 ani-select-left/right 的 OutQuad 缓动。
// [GameCSS] itemquickslotview2.css:331-332 the OutQuad easing of ani-select-left/right.
float OutQuad(float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    return 1.0f - (1.0f - t) * (1.0f - t);
}

// [GameSeq] cd_seq_ui_itemquickslot_all_appear.paseq 的 _interpolationMode 名称（cdkit dump --names）：4 OutSine、7 OutQuad、13 OutQuart。
// [GameSeq] the _interpolationMode names of cd_seq_ui_itemquickslot_all_appear.paseq (cdkit dump --names): 4 OutSine, 7 OutQuad, 13 OutQuart.
float OutSine(float t) noexcept {
    return std::sin(std::clamp(t, 0.0f, 1.0f) * 1.5707963268f);
}

float OutQuart(float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inverse = 1.0f - t;
    return 1.0f - inverse * inverse * inverse * inverse;
}

// 单段关键帧求值：段落起点为 0、终点 endMs，返回该段内按缓动映射的 0..1。
// One keyframe interval: from 0 to endMs, mapped to 0..1 by the given easing.
float Ramp(ULONGLONG elapsed, ULONGLONG endMs, float (*ease)(float)) noexcept {
    if (endMs == 0) return 1.0f;
    return ease(static_cast<float>(std::min(elapsed, endMs)) / static_cast<float>(endMs));
}

// [GameCSS] itemquickslotview2.css:343-352 ani-select-left/right 关键帧：缩放 0.7 -> 1.13（70%）-> 1.0，透明度 0 -> 1（70%）。
// [GameCSS] itemquickslotview2.css:343-352 ani-select-left/right keyframes: scale 0.7 -> 1.13 (70%) -> 1.0 and opacity 0 -> 1 (70%).
float SelectKeyframeScale(float t) noexcept {
    // [GameCSS] itemquickslotview2.css:331-332 animation-timing-function OutQuad 逐关键帧区间生效。
    // [GameCSS] itemquickslotview2.css:331-332 the OutQuad timing function applies to each keyframe interval.
    t = std::clamp(t, 0.0f, 1.0f);
    if (t < 0.7f) return 0.7f + (1.13f - 0.7f) * OutQuad(t / 0.7f);
    return 1.13f + (1.0f - 1.13f) * OutQuad((t - 0.7f) / 0.3f);
}

float SelectKeyframeAlpha(float t) noexcept {
    return OutQuad(std::clamp(t, 0.0f, 1.0f) / 0.7f);
}

D2D1_POINT_2F Polar(float radius, float angle) noexcept {
    return D2D1::Point2F(radius * std::sin(angle), -radius * std::cos(angle));
}

// 以锁外快照定位条目下标；返回 false 表示目标已不存在。
// Locate item indices from an unlocked snapshot; false means the target no longer exists.
bool FindItem(const std::vector<RegisteredMod>& mods, const RadialSlice& slice, std::size_t& mi, std::size_t& ti,
              std::size_t& si, std::size_t& ii) {
    for (mi = 0; mi < mods.size(); ++mi) {
        if (mods[mi].mod_id != slice.mod_id) continue;
        const auto& tabs = mods[mi].tabs;
        for (ti = 0; ti < tabs.size(); ++ti) {
            if (tabs[ti].key != slice.tab_key) continue;
            for (si = 0; si < tabs[ti].sections.size(); ++si)
                for (ii = 0; ii < tabs[ti].sections[si].items.size(); ++ii)
                    if (tabs[ti].sections[si].items[ii].key == slice.item_key) return true;
        }
        return false;
    }
    return false;
}

std::size_t FindMod(const std::vector<RegisteredMod>& mods, const std::string& modId) {
    for (std::size_t i = 0; i < mods.size(); ++i) if (mods[i].mod_id == modId) return i;
    return SIZE_MAX;
}

// 加载某个模组的全部页签内容（回调在注册表的看门狗下、锁外执行）。
// Load all tab contents of one mod (callbacks run under the registry watchdog, outside locks).
std::vector<RegisteredMod> LoadModContent(std::size_t index, const std::string& lang) {
    auto& registry = ModRegistry::Instance();
    registry.EnsureModTabsLoaded(index, lang);
    auto mods = registry.GetModsSnapshot();
    if (index >= mods.size()) return mods;
    for (std::size_t t = 0; t < mods[index].tabs.size(); ++t) registry.EnsureTabContentLoaded(index, t, lang);
    return registry.GetModsSnapshot();
}

bool HasQuickItems(const RegisteredMod& mod) {
    for (const auto& tab : mod.tabs) {
        if (tab.is_homepage) continue;
        for (const auto& section : tab.sections)
            for (const auto& item : section.items)
                if (RadialMenu::IsQuickActionable(section, item)) return true;
    }
    return false;
}

} // namespace

int RadialMenu::SliceFromVector(float dx, float dy, std::size_t count, float deadzone) noexcept {
    if (count == 0 || !std::isfinite(dx) || !std::isfinite(dy)) return -1;
    if (dx * dx + dy * dy < deadzone * deadzone) return -1;
    float angle = std::atan2(dx, -dy);
    if (angle < 0.0f) angle += kTwoPi;
    const float step = kTwoPi / static_cast<float>(count);
    const auto index = static_cast<std::size_t>(std::floor((angle + step * 0.5f) / step)) % count;
    return static_cast<int>(index);
}

int RadialMenu::OccupiedSlot(float dx, float dy, float deadzone) const noexcept {
    const int slot = SliceFromVector(dx, dy, kRingSlots, deadzone);
    return slot >= 0 && static_cast<std::size_t>(slot) < m_slices.size() ? slot : -1;
}

bool RadialMenu::IsQuickActionable(const RegisteredSection& section, const RegisteredItem& item) noexcept {
    if (section.hidden || item.hidden || item.read_only || (item.radial_flags & CRIMSON_RADIAL_HIDE)) return false;
    switch (item.control_type) {
        case CRIMSON_CONTROL_TOGGLE:
        case CRIMSON_CONTROL_SLIDER:
        case CRIMSON_CONTROL_NUMBER:
            return true;
        // 需要确认的按钮在轮盘中跳过，仍可在完整菜单里经确认弹窗执行。
        // Buttons that need confirmation are skipped in the radial and stay available through the full menu's confirm modal.
        case CRIMSON_CONTROL_BUTTON:
            return item.confirm_message.empty();
        case CRIMSON_CONTROL_DROPDOWN:
        case CRIMSON_CONTROL_ENUM_BUTTON:
            return !item.options.empty();
        default:
            return false;
    }
}

bool RadialMenu::HasValueStep(CrimsonControlType type) noexcept {
    return type == CRIMSON_CONTROL_DROPDOWN || type == CRIMSON_CONTROL_ENUM_BUTTON ||
           type == CRIMSON_CONTROL_SLIDER || type == CRIMSON_CONTROL_NUMBER;
}

void RadialMenu::Open(bool holdActive, ULONGLONG now) {
    // 淡出途中重新打开时从当前透明度继续淡入，避免闪烁。
    // Reopening during the fade-out continues from the current opacity to avoid flicker.
    m_open = true;
    m_closing = false;
    m_visible.store(true, std::memory_order_release);
    m_holdActive = holdActive;
    m_menuRequested = false;
    m_level = 1;
    m_modId.clear();
    m_page = 0;
    m_hovered = -1;
    m_hoverTick = now;
    m_openTick = now;
    m_cursorX = m_cursorY = 0.0f;
    m_dirty = true;
    // [GameCSS] itemquickslotview2.css:3 .item-quickslot-body.cpp-show sound-event: ui__button__default。
    // [GameCSS] itemquickslotview2.css:3 .item-quickslot-body.cpp-show sound-event: ui__button__default.
    audio::Play(CRIMSON_SOUND_DEFAULT);
}

void RadialMenu::Close(ULONGLONG now) {
    if (!m_open) return;
    m_open = false;
    m_closing = true;
    m_holdActive = false;
    m_closeTick = now;
    // [GameCSS] itemquickslotview2.css:4 .item-quickslot-body.cpp-hide 同样使用 ui__button__default。
    // [GameCSS] itemquickslotview2.css:4 .item-quickslot-body.cpp-hide also uses ui__button__default.
    audio::Play(CRIMSON_SOUND_DEFAULT);
}

void RadialMenu::Reset() noexcept {
    m_open = m_closing = m_holdActive = m_menuRequested = false;
    m_visible.store(false, std::memory_order_release);
    m_level = 1;
    m_modId.clear();
    m_hovered = -1;
}

float RadialMenu::Alpha(ULONGLONG now) const noexcept {
    // [GameSeq] 轮盘本体取 QuikSlotTabbarBodyWrap 的 _opacity 与 _opacity-weight 合成（原生 alpha = encode(opacity) × weight）。
    // [GameSeq] The wheel body composes QuikSlotTabbarBodyWrap's _opacity and _opacity-weight (native alpha = encode(opacity) x weight).
    if (m_closing) {
        const ULONGLONG elapsed = now > m_closeTick ? now - m_closeTick : 0;
        const float inverse = Ramp(elapsed, kDisappearBoxMs, OutQuart);
        return shader::NativeTextureOpacity(1.0f - Ramp(elapsed, kDisappearBoxMs, [](float t) { return t; }), 1.0f - inverse);
    }
    if (!m_open) return 0.0f;
    const ULONGLONG elapsed = now > m_openTick ? now - m_openTick : 0;
    return shader::NativeTextureOpacity(Ramp(elapsed, kAppearBoxOpacityMs, OutQuad),
                                       Ramp(elapsed, kAppearBoxWeightMs, OutQuart));
}

float RadialMenu::DimAlpha(ULONGLONG now) const noexcept {
    // [GameSeq] 全屏暗化挂在视图根 UI_UIViewMaxSize 上：淡入 0..60 piece（17ms，OutQuad × OutQuart），
    // 淡出时 _opacity 保持 1 到 540 piece（150ms）再线性降到 0（600 piece）。
    // [GameSeq] The full-screen dim belongs to the view root UI_UIViewMaxSize: the appear runs 0..60 pieces (17 ms, OutQuad x OutQuart),
    // while the disappear holds _opacity at 1 until piece 540 (150 ms) and then falls linearly to 0 by piece 600.
    if (m_closing) {
        const ULONGLONG elapsed = now > m_closeTick ? now - m_closeTick : 0;
        const ULONGLONG fall = elapsed > kDisappearViewHoldMs ? elapsed - kDisappearViewHoldMs : 0;
        return shader::NativeTextureOpacity(1.0f - Ramp(fall, kDisappearBoxMs - kDisappearViewHoldMs, [](float t) { return t; }),
                                           1.0f - Ramp(elapsed, kDisappearBoxMs, OutQuart));
    }
    if (!m_open) return 0.0f;
    const ULONGLONG elapsed = now > m_openTick ? now - m_openTick : 0;
    return shader::NativeTextureOpacity(Ramp(elapsed, kAppearBoxOpacityMs, OutQuad),
                                       Ramp(elapsed, kAppearBoxOpacityMs, OutQuart));
}

float RadialMenu::BoxScale(ULONGLONG now) const noexcept {
    // [GameSeq] QuikSlotTabbarBodyWrap 的 _scale-x/_scale-y：出现 0.85→1（0..960 piece，OutQuart），离开 1→0.9（0..600 piece，OutQuart）。
    // [GameSeq] QuikSlotTabbarBodyWrap _scale-x/_scale-y: 0.85->1 on appear (pieces 0..960, OutQuart) and 1->0.9 on disappear (pieces 0..600, OutQuart).
    if (m_closing) {
        const ULONGLONG elapsed = now > m_closeTick ? now - m_closeTick : 0;
        return 1.0f - (1.0f - kDisappearBoxScale) * Ramp(elapsed, kDisappearBoxMs, OutQuart);
    }
    const ULONGLONG elapsed = now > m_openTick ? now - m_openTick : 0;
    return kAppearBoxScale + (1.0f - kAppearBoxScale) * Ramp(elapsed, kAppearBoxScaleMs, OutQuart);
}

std::string RadialMenu::SliceIdentity(int index) const {
    if (index < 0 || static_cast<std::size_t>(index) >= m_slices.size()) return {};
    const auto& s = m_slices[static_cast<std::size_t>(index)];
    return std::to_string(static_cast<int>(s.kind)) + "\n" + s.mod_id + "\n" + s.tab_key + "\n" + s.item_key;
}

// 重新从注册表构建当前层级的扇区；保留按身份匹配的悬停项与页码。
// Rebuild the current level's slices from the registry, keeping the hovered slice by identity and the page.
void RadialMenu::Rebuild(const std::string& lang) {
    auto& registry = ModRegistry::Instance();
    const std::string hovered = SliceIdentity(m_hovered);
    m_entries.clear();
    m_fixed.clear();
    m_modTitle.clear();
    m_modUnsaved = false;
    if (m_level == 2) {
        auto mods = registry.GetModsSnapshot();
        const std::size_t index = FindMod(mods, m_modId);
        if (index == SIZE_MAX) {
            // 模组已注销：回到第一层。
            // The mod was unregistered: return to level 1.
            m_level = 1;
            m_modId.clear();
            m_page = 0;
        } else {
            mods = LoadModContent(index, lang);
            if (index < mods.size() && mods[index].mod_id == m_modId) {
                const auto& mod = mods[index];
                m_modTitle = DisplayName(mod);
                std::vector<RadialSlice> pinned, normal;
                for (const auto& tab : mod.tabs) {
                    if (tab.is_homepage) continue;
                    for (const auto& section : tab.sections) {
                        for (const auto& item : section.items) {
                            if (!IsQuickActionable(section, item)) continue;
                            RadialSlice slice;
                            slice.kind = RadialSliceKind::Item;
                            slice.mod_id = mod.mod_id;
                            slice.tab_key = tab.key;
                            slice.item_key = item.key;
                            slice.title = item.title.empty() ? item.key : item.title;
                            slice.value = ModRegistry::FormatItemValue(item);
                            slice.detail = item.description;
                            slice.control = item.control_type;
                            if ((item.control_type == CRIMSON_CONTROL_SLIDER || item.control_type == CRIMSON_CONTROL_NUMBER) &&
                                item.max_value > item.min_value) {
                                const float current = item.is_integer || item.current_value.type == CRIMSON_VALUE_INT
                                    ? static_cast<float>(item.current_value.int_val) : item.current_value.float_val;
                                slice.gauge = std::clamp((current - item.min_value) / (item.max_value - item.min_value), 0.0f, 1.0f);
                            }
                            ((item.radial_flags & CRIMSON_RADIAL_PIN) ? pinned : normal).push_back(std::move(slice));
                        }
                    }
                }
                m_entries = std::move(pinned);
                m_entries.insert(m_entries.end(), std::make_move_iterator(normal.begin()), std::make_move_iterator(normal.end()));
                // 未开启自动保存时提供保存扇区，与完整菜单的手动保存一致。
                // Without auto-save offer a Save slice, matching the full menu's manual save.
                m_modUnsaved = mod.has_unsaved_changes && !HostConfigStore::Instance().GetSnapshot().auto_save;
                if (m_modUnsaved) {
                    RadialSlice save;
                    save.kind = RadialSliceKind::Save;
                    save.mod_id = mod.mod_id;
                    save.title = I18nManager::Instance().GetText("cmm_key_save", "Save");
                    m_fixed.push_back(std::move(save));
                }
                RadialSlice back;
                back.kind = RadialSliceKind::Back;
                back.title = I18nManager::Instance().GetText("cmm_key_back", "Back");
                m_fixed.push_back(std::move(back));
            }
        }
    }
    if (m_level == 1) {
        registry.EnsureModListInfoLoaded(lang);
        auto mods = registry.GetModsSnapshot();
        std::vector<std::size_t> order;
        const std::size_t host = FindMod(mods, kHostModId);
        if (host != SIZE_MAX) order.push_back(host);
        for (std::size_t i = 0; i < mods.size(); ++i) if (i != host) order.push_back(i);
        for (const auto index : order) {
            if (index == host) {
                // 宿主只有在存在可快速调整的设置时才显示。
                // The host is shown only when it has quick-actionable settings.
                const auto loaded = LoadModContent(index, lang);
                if (index >= loaded.size() || loaded[index].mod_id != kHostModId || !HasQuickItems(loaded[index])) continue;
            }
            const auto& mod = mods[index];
            RadialSlice slice;
            slice.kind = RadialSliceKind::Mod;
            slice.mod_id = mod.mod_id;
            slice.title = DisplayName(mod);
            slice.detail = mod.mod_author;
            if (!mod.mod_version.empty()) slice.value = "v" + mod.mod_version;
            m_entries.push_back(std::move(slice));
        }
    }
    m_revision = registry.GetRevision();
    m_lang = lang;
    m_dirty = false;
    Paginate();
    int restored = -1;
    for (std::size_t i = 0; !hovered.empty() && i < m_slices.size(); ++i)
        if (SliceIdentity(static_cast<int>(i)) == hovered) restored = static_cast<int>(i);
    m_hovered = restored;
}

// 分页：条目放不满 8 格环（第一层 8 个模组，第二层扣除返回与保存扇区）时分页，“更多”扇区翻页，固定扇区（保存、返回）出现在每一页。
// Paging: entries that do not fit the 8-slot ring (8 mods on level 1, level 2 minus its Back and Save slices) are paged with a More slice; fixed slices (Save, Back) appear on every page.
void RadialMenu::Paginate() {
    const std::size_t capacity = kMaxSlices - m_fixed.size();
    const bool paged = m_entries.size() > capacity;
    const std::size_t perPage = paged ? capacity - 1 : capacity;
    m_pageCount = paged ? (m_entries.size() + perPage - 1) / perPage : 1;
    if (m_page >= m_pageCount) m_page = m_pageCount - 1;
    m_slices.clear();
    const std::size_t begin = m_page * perPage;
    for (std::size_t i = begin; i < m_entries.size() && i < begin + perPage; ++i) m_slices.push_back(m_entries[i]);
    if (paged) {
        RadialSlice more;
        more.kind = RadialSliceKind::More;
        more.title = I18nManager::Instance().GetText("cmm_radial_more", "More");
        more.value = std::to_string(m_page + 1) + " / " + std::to_string(m_pageCount);
        m_slices.push_back(std::move(more));
    }
    m_slices.insert(m_slices.end(), m_fixed.begin(), m_fixed.end());
}

void RadialMenu::EnterMod(const std::string& modId, const std::string& lang) {
    m_level = 2;
    m_modId = modId;
    m_page = 0;
    m_hovered = -1;
    Rebuild(lang);
}

void RadialMenu::GoBack(const std::string& lang) {
    const std::string previous = m_modId;
    m_level = 1;
    m_modId.clear();
    m_hovered = -1;
    m_page = 0;
    Rebuild(lang);
    // 返回第一层时定位到刚才的模组所在页并保持悬停。
    // Returning to level 1 jumps to the page of the mod just left and keeps it hovered.
    for (std::size_t page = 0; page < m_pageCount; ++page) {
        m_page = page;
        Paginate();
        for (std::size_t i = 0; i < m_slices.size(); ++i)
            if (m_slices[i].kind == RadialSliceKind::Mod && m_slices[i].mod_id == previous) { m_hovered = static_cast<int>(i); return; }
    }
    m_page = 0;
    Paginate();
}

void RadialMenu::SetHovered(int index, ULONGLONG now, bool sound) {
    if (index >= static_cast<int>(m_slices.size())) index = -1;
    if (index == m_hovered) return;
    m_hovered = index;
    m_hoverTick = now;
    // [GameHTML] settingsview.html：焦点切换沿用菜单的导航音效。
    // [GameHTML] settingsview.html: focus changes reuse the menu's navigate sound.
    // [GameHTML] itemquickslotview2.html:222 focus-sound: ui_button_click_control（进入格时）。
    // [GameHTML] itemquickslotview2.html:222 focus-sound: ui_button_click_control when a slot is entered.
    if (index >= 0 && sound) audio::Play(CRIMSON_SOUND_SCROLL);
}

void RadialMenu::Rotate(int delta, ULONGLONG now) {
    if (m_slices.empty()) return;
    const int count = static_cast<int>(m_slices.size());
    const int start = m_hovered < 0 ? (delta > 0 ? -1 : 0) : m_hovered;
    SetHovered(((start + delta) % count + count) % count, now, true);
}

void RadialMenu::ChangePage(int delta, ULONGLONG now) {
    if (m_pageCount <= 1) return;
    const auto count = static_cast<int>(m_pageCount);
    m_page = static_cast<std::size_t>(((static_cast<int>(m_page) + delta) % count + count) % count);
    Paginate();
    m_hovered = -1;
    m_hoverTick = now;
    // [GameHTML] itemquickslotview2.html:125,126 QuickSlotSelectPrev/NextKeyGuide trigger-sound: ui__button__click__tick。
    // [GameHTML] itemquickslotview2.html:125,126 QuickSlotSelectPrev/NextKeyGuide trigger-sound: ui__button__click__tick.
    audio::Play(CRIMSON_SOUND_TICK);
}

bool RadialMenu::SaveActiveMod() {
    auto& registry = ModRegistry::Instance();
    const auto mods = registry.GetModsSnapshot();
    const std::size_t index = FindMod(mods, m_modId);
    if (index == SIZE_MAX || !registry.SaveMod(index, m_modId.c_str())) return false;
    HostConfigStore::Instance().RequestAsyncSave();
    return true;
}

// 通过与完整菜单相同的 InteractWithItem 路径修改；按身份重新定位并在注册表内再次校验。
// Change values through the same InteractWithItem path as the full menu, re-resolving by identity and re-validating inside the registry.
bool RadialMenu::ApplyItem(const RadialSlice& slice, int direction) {
    auto& registry = ModRegistry::Instance();
    const auto mods = registry.GetModsSnapshot();
    std::size_t mi = 0, ti = 0, si = 0, ii = 0;
    if (!FindItem(mods, slice, mi, ti, si, ii)) return false;
    const auto& section = mods[mi].tabs[ti].sections[si];
    const auto& item = section.items[ii];
    if (!IsQuickActionable(section, item)) return false;
    int delta = 0;
    switch (item.control_type) {
        // 开关、按钮与下拉的主操作沿用完整菜单的激活（delta 0），包括激活事件。
        // The primary action of toggles, buttons and dropdowns reuses the full menu's activation (delta 0), including the activated event.
        case CRIMSON_CONTROL_TOGGLE:
        case CRIMSON_CONTROL_BUTTON:
            delta = 0;
            break;
        case CRIMSON_CONTROL_DROPDOWN:
            delta = direction;
            break;
        // 枚举按钮在 delta 0 时是触发按钮，轮盘中主操作改为切换到下一项。
        // An enum button triggers on delta 0, so the radial's primary action cycles to the next option instead.
        case CRIMSON_CONTROL_ENUM_BUTTON:
        case CRIMSON_CONTROL_SLIDER:
        case CRIMSON_CONTROL_NUMBER:
            delta = direction == 0 ? 1 : direction;
            break;
        default:
            return false;
    }
    if (!registry.InteractWithItem(mi, ti, si, ii, delta, nullptr,
                                   slice.mod_id.c_str(), slice.tab_key.c_str(), slice.item_key.c_str())) return false;
    // 与完整菜单 AutoSaveActiveMod 相同：仅在开启自动保存且页签不自主管理时保存并请求写盘。
    // Same as the full menu's AutoSaveActiveMod: save and request a write only with auto-save on and an unmanaged tab.
    if (HostConfigStore::Instance().GetSnapshot().auto_save && !mods[mi].managed_tabs.contains(slice.tab_key)) {
        registry.SaveMod(mi, slice.mod_id.c_str());
        HostConfigStore::Instance().RequestAsyncSave();
    }
    return true;
}

void RadialMenu::Activate(int index, int direction, const std::string& lang, ULONGLONG now) {
    if (index < 0 || static_cast<std::size_t>(index) >= m_slices.size()) return;
    const RadialSlice slice = m_slices[static_cast<std::size_t>(index)];
    switch (slice.kind) {
        case RadialSliceKind::Mod:
            // [GameHTML] quickslotitem.thtml:19,42 页签箭头 trigger-sound: ui__menu__tep（切换内容层级）。
            // [GameHTML] quickslotitem.thtml:19,42 the tab arrow trigger-sound: ui__menu__tep when the content level changes.
            audio::Play(CRIMSON_SOUND_TAB);
            EnterMod(slice.mod_id, lang);
            break;
        case RadialSliceKind::Back:
            audio::Play(CRIMSON_SOUND_CANCEL);
            GoBack(lang);
            break;
        case RadialSliceKind::More:
            // [GameHTML] itemquickslotview2.html:125,126 QuickSlotSelectPrev/NextKeyGuide trigger-sound: ui__button__click__tick：
            // 轮盘的上一页/下一页即这两支键位提示，翻页沿用同一声音。
            // [GameHTML] itemquickslotview2.html:125,126 QuickSlotSelectPrev/NextKeyGuide trigger-sound: ui__button__click__tick:
            // the wheel's previous/next page are those two keyguides, so paging reuses the same sound.
            audio::Play(CRIMSON_SOUND_TICK);
            ChangePage(direction < 0 ? -1 : 1, now);
            break;
        case RadialSliceKind::Save:
            audio::Play(SaveActiveMod() ? CRIMSON_SOUND_CONFIRM : CRIMSON_SOUND_CANCEL);
            m_dirty = true;
            break;
        case RadialSliceKind::Item:
            // [GameHTML] itemquickslotview2.html:127,130 QuickSlotSelectKeyGuide trigger-sound: ui__button__click__a。
            // [GameHTML] itemquickslotview2.html:127,130 QuickSlotSelectKeyGuide trigger-sound: ui__button__click__a.
            audio::Play(ApplyItem(slice, direction) ? CRIMSON_SOUND_CONFIRM : CRIMSON_SOUND_CANCEL);
            m_dirty = true;
            break;
    }
}

bool RadialMenu::Update(const RadialInput& input, const std::string& lang, const ViewportMetrics& vp, ULONGLONG now) {
    if (!IsVisible()) return false;
    if (m_closing) {
        if (now - m_closeTick >= kDisappearMs) {
            m_closing = false;
            m_visible.store(false, std::memory_order_release);
            return false;
        }
        return true;
    }
    if (m_dirty || lang != m_lang || ModRegistry::Instance().GetRevision() != m_revision) Rebuild(lang);
    // 独立弹窗（如重启提示）占用输入时轮盘保持显示但不响应。
    // While a standalone dialog (such as the restart notice) owns input the radial stays visible but inert.
    if (input.blocked) return true;

    const float cx = vp.viewW * 0.5f;
    const float cy = vp.viewH * 0.5f;
    const auto mouseSlice = [&] {
        return input.mouse.valid ? OccupiedSlot(input.mouse.x - cx, input.mouse.y - cy, kMouseDeadzone) : -1;
    };
    // [GameHTML] quickslotitem.thtml:114-121 RadialCursor max-line-distance 100：指针线跟随最近一次的鼠标或摇杆方向，最长 100px。
    // [GameHTML] quickslotitem.thtml:114-121 RadialCursor max-line-distance 100: the cursor line follows the latest mouse or stick direction, at most 100px.
    const auto pointCursor = [&](float dx, float dy, float length) {
        const float distance = std::sqrt(dx * dx + dy * dy);
        const float scale = distance > 0.0f ? std::min(length, 100.0f) / distance : 0.0f;
        m_cursorX = dx * scale;
        m_cursorY = dy * scale;
    };
    // 鼠标移动按角度选择，死区内取消选择；摇杆超出死区时选择，回中后保留上次选择；空格不可选。
    // Mouse movement selects by angle and clears inside the deadzone; the stick selects beyond its deadzone and keeps the selection when centered; empty slots are not selectable.
    if (input.mouse.valid && input.mouse.moved) {
        SetHovered(mouseSlice(), now, true);
        const float dx = input.mouse.x - cx, dy = input.mouse.y - cy;
        const float distance = std::sqrt(dx * dx + dy * dy);
        pointCursor(dx, dy, distance < kMouseDeadzone ? 0.0f : distance);
    }
    const float stick = std::sqrt(input.stickX * input.stickX + input.stickY * input.stickY);
    if (stick >= kStickDeadzone) {
        SetHovered(OccupiedSlot(input.stickX, -input.stickY, 0.0f), now, true);
        pointCursor(input.stickX, -input.stickY, 100.0f * std::min(stick, 1.0f));
    } else if (input.gamepad) {
        pointCursor(0.0f, 0.0f, 0.0f);
    }

    // 第一层按住触发键时松开：选中模组则进入其轮盘（之后保持打开），否则关闭。
    // Releasing the held trigger on level 1 opens the hovered mod's ring (which then stays open), otherwise closes.
    if (m_holdActive && !input.triggerHeld) {
        m_holdActive = false;
        if (m_level == 1) {
            if (m_hovered >= 0) Activate(m_hovered, 0, lang, now);
            else { Close(now); return true; }
        }
    }

    const auto hoveredSteps = [&] {
        return m_hovered >= 0 && static_cast<std::size_t>(m_hovered) < m_slices.size() &&
               m_slices[static_cast<std::size_t>(m_hovered)].kind == RadialSliceKind::Item &&
               HasValueStep(m_slices[static_cast<std::size_t>(m_hovered)].control);
    };
    if (input.mouse.leftClicked) {
        const int index = mouseSlice();
        if (index >= 0) { SetHovered(index, now, false); Activate(index, 0, lang, now); }
    }
    if (m_open && input.mouse.rightClicked) {
        const int index = input.mouse.valid ? mouseSlice() : m_hovered;
        if (index >= 0) SetHovered(index, now, false);
        // 右键在可步进的扇区上为反向操作，否则返回上一层或关闭。
        // Right-click reverses the action on a stepping slice, otherwise goes back a level or closes.
        if (index >= 0 && hoveredSteps()) Activate(index, -1, lang, now);
        else if (m_level == 2) {
            // [GameHTML] itemquickslotview2.html:114 QuickSlotKeyguideDepthExitSet trigger-sound: ui__button__click__x。
            // [GameHTML] itemquickslotview2.html:114 QuickSlotKeyguideDepthExitSet trigger-sound: ui__button__click__x.
            audio::Play(CRIMSON_SOUND_CANCEL);
            GoBack(lang);
        }
        else Close(now);
    }
    if (m_open && input.mouse.wheelDelta != 0.0f) {
        const int direction = input.mouse.wheelDelta > 0.0f ? 1 : -1;
        if (hoveredSteps()) Activate(m_hovered, direction, lang, now);
        else ChangePage(-direction, now);
    }

    for (const auto action : input.actions) {
        if (!m_open) break;
        switch (action) {
            case OverlayAction::RadialTrigger:
                Close(now);
                break;
            case OverlayAction::ToggleOpen:
                m_menuRequested = true;
                Close(now);
                break;
            // 手柄 B 在第二层返回第一层；Esc（键盘）或第一层的 B 关闭轮盘。
            // Gamepad B goes from level 2 back to level 1; Esc (keyboard) or B on level 1 closes the radial.
            case OverlayAction::BackOrClose:
                if (input.gamepad && m_level == 2) {
                    // [GameHTML] itemquickslotview2.html:114 退出层级音效。
                    // [GameHTML] itemquickslotview2.html:114 exit-depth sound.
                    audio::Play(CRIMSON_SOUND_CANCEL);
                    GoBack(lang);
                }
                else Close(now);
                break;
            case OverlayAction::Activate:
            case OverlayAction::SaveSettings:
                if (m_hovered >= 0) Activate(m_hovered, 0, lang, now);
                break;
            case OverlayAction::PrevTab:
            case OverlayAction::NextTab: {
                const int direction = action == OverlayAction::NextTab ? 1 : -1;
                if (hoveredSteps()) Activate(m_hovered, direction, lang, now);
                else ChangePage(direction, now);
                break;
            }
            // 手柄方向由摇杆角度决定，忽略其生成的导航动作；键盘上下轮换选择，左右在可步进扇区上调整。
            // Gamepad direction comes from the stick angle, so its navigation actions are ignored; keyboard up/down rotates, left/right steps a stepping slice.
            case OverlayAction::NavUp:
            case OverlayAction::NavDown:
                if (!input.gamepad) Rotate(action == OverlayAction::NavDown ? 1 : -1, now);
                break;
            case OverlayAction::NavLeft:
            case OverlayAction::NavRight: {
                if (input.gamepad) break;
                const int direction = action == OverlayAction::NavRight ? 1 : -1;
                if (hoveredSteps()) Activate(m_hovered, direction, lang, now);
                else Rotate(direction, now);
                break;
            }
            default:
                break;
        }
    }
    if (m_open && m_dirty) Rebuild(lang);
    return true;
}

void RadialMenu::ReleaseResources() {
    m_fmtTitle.Reset();
    m_fmtValue.Reset();
    m_fmtCenterTitle.Reset();
    m_fmtCenterBody.Reset();
    m_fmtLang.clear();
    m_fmtFamily.clear();
    m_fmtCollection = nullptr;
    m_ellipsized.clear();
}

// 使用菜单同一字体族与游戏字体集创建居中文字格式，语言或字体变化时重建。
// Create centered text formats from the menu's font family and game font collection, rebuilding on language or font changes.
void RadialMenu::EnsureFormats(IDWriteFactory* dwrite, const std::string& lang) {
    if (!dwrite) return;
    const std::wstring family = FontLoader::Instance().ResolveFontFamilyForLanguage(lang);
    // 字体集由加载器以 ComPtr 持有，这里只借用原始指针做族名查找与变化检测。
    // The loader owns the collection through a ComPtr; borrow the raw pointer for family lookups and change detection.
    const auto collectionRef = FontLoader::Instance().GetFontCollection();
    IDWriteFontCollection* collection = collectionRef.Get();
    if (m_fmtTitle && m_fmtLang == lang && m_fmtFamily == family && m_fmtCollection == collection) return;
    m_fmtTitle.Reset(); m_fmtValue.Reset(); m_fmtCenterTitle.Reset(); m_fmtCenterBody.Reset();
    m_ellipsized.clear();
    m_fmtLang = lang; m_fmtFamily = family; m_fmtCollection = collection;
    IDWriteFontCollection* use = nullptr;
    if (collection) {
        UINT32 index = 0;
        BOOL exists = FALSE;
        if (SUCCEEDED(collection->FindFamilyName(family.c_str(), &index, &exists)) && exists) use = collection;
    }
    const auto make = [&](float size, bool wrap, Microsoft::WRL::ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dwrite->CreateTextFormat(family.c_str(), use, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                            DWRITE_FONT_STRETCH_NORMAL, size, L"", &out)) || !out) return;
        out->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    // [GameCSS] cdcommon_font.css:26,34：扇区标签 19px，数值与说明 17px；itemquickslotview2.css:58 中心提示名 28px。
    // [GameCSS] cdcommon_font.css:26,34: slice labels at 19px, values and captions at 17px; itemquickslotview2.css:58 puts the center tooltip name at 28px.
    make(19.0f, false, m_fmtTitle);
    make(17.0f, false, m_fmtValue);
    make(28.0f, true, m_fmtCenterTitle);
    make(17.0f, true, m_fmtCenterBody);
}

// 超出宽度时截断并加省略号，结果按文本与宽度缓存。
// Truncate with an ellipsis when too wide, caching the result by text and width.
std::wstring RadialMenu::Ellipsize(const UiTheme& theme, const std::string& text, IDWriteTextFormat* format, float maxWidth) {
    std::wstring wide = Utf8ToWide(text);
    if (wide.empty() || !format) return wide;
    std::wstring key = wide;
    key += L'\x1f';
    key += std::to_wstring(static_cast<int>(maxWidth));
    key += format == m_fmtTitle.Get() ? L't' : L'v';
    if (const auto found = m_ellipsized.find(key); found != m_ellipsized.end()) return found->second;
    std::wstring result = wide;
    if (theme.MeasureTextWidth(wide, format, 4000.0f) > maxWidth) {
        std::size_t keep = wide.size();
        while (keep > 1) {
            --keep;
            if (keep > 0 && IS_LOW_SURROGATE(wide[keep]) && IS_HIGH_SURROGATE(wide[keep - 1])) --keep;
            result = wide.substr(0, keep) + L"…";
            if (theme.MeasureTextWidth(result, format, 4000.0f) <= maxWidth) break;
        }
    }
    if (m_ellipsized.size() > 512) m_ellipsized.clear();
    m_ellipsized.emplace(std::move(key), result);
    return result;
}

void RadialMenu::Render(ID2D1RenderTarget* dc, const UiTheme& theme, IDWriteFactory* dwrite, const ViewportMetrics& vp,
                        const std::string& lang, ULONGLONG now) {
    if (!dc || !IsVisible()) return;
    const float alpha = Alpha(now);
    if (alpha <= 0.0f) return;
    EnsureFormats(dwrite, lang);
    D2D1_MATRIX_3X2_F previous{};
    dc->GetTransform(&previous);
    const auto base = D2D1::Matrix3x2F::Scale(vp.scale, vp.scale) * D2D1::Matrix3x2F::Translation(vp.originX, vp.originY);
    const float cx = vp.viewW * 0.5f;
    const float cy = vp.viewH * 0.5f;
    // [GameSeq] 缩放取 QuikSlotTabbarBodyWrap 的关键帧，与透明度各走各的轨道。
    // [GameSeq] The scale follows QuikSlotTabbarBodyWrap's keyframes on its own track, independent of the alpha.
    const float scale = BoxScale(now);
    const bool layer = alpha < 0.999f;
    const auto previousAntialias = dc->GetAntialiasMode();
    dc->SetTransform(base);
    dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    // [GameCSS] itemquickslotview2.css:6 .opacity-quickslot-bg mask-gradient-start-opacity 0.9；cdcommon.css:109 #MainMenuDimmed × #222325 multiply：
    // 轮盘与弹窗共用同一层全屏暗化，本身只按 alpha 淡出，因此绘制在图层之外。
    // [GameCSS] itemquickslotview2.css:6 .opacity-quickslot-bg mask-gradient-start-opacity 0.9; cdcommon.css:109 #MainMenuDimmed x #222325 multiply:
    // the wheel shares the modal full-screen dim, which fades by alpha alone and is therefore drawn outside the layer.
    {
        RenderContext dim{};
        dim.dc = dc;
        dim.theme = &theme;
        dim.viewport = vp;
        Widgets::RenderModalBackdrop(dim, DimAlpha(now));
    }
    if (layer) {
        D2D1_LAYER_PARAMETERS lp{};
        lp.contentBounds = D2D1::InfiniteRect();
        lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
        lp.opacity = alpha;
        dc->PushLayer(lp, nullptr);
    }
    auto& assets = OverlayAssets::Instance();
    const auto wheel = D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(cx, cy) * base;
    // [GameSeq] 聚焦扇区按 ani-select-left/right 的 0.12s 进度求值，其余格保持静止态。
    // [GameSeq] The focused segment evaluates the 0.12s ani-select-left/right progress; every other slot stays at rest.
    const float focusT = std::clamp(static_cast<float>(now - m_hoverTick) / static_cast<float>(kFocusMs), 0.0f, 1.0f);
    const float focusScale = SelectKeyframeScale(focusT);
    const float focusAlpha = SelectKeyframeAlpha(focusT);
    const std::size_t count = std::min(m_slices.size(), kRingSlots);
    const float step = kTwoPi / static_cast<float>(kRingSlots);
    const float slotAngle = 360.0f / static_cast<float>(kRingSlots);
    // [GameCSS] templatecommon.css:1893 .quickslot-bg background-image cd_hud_itemquickslot_bg_00 900x900 画进 650px 轮盘盒、background-color #333030 multiply。
    // [GameCSS] templatecommon.css:1893 .quickslot-bg draws cd_hud_itemquickslot_bg_00 (900x900) into the 650px wheel box with background-color #333030 multiply.
    dc->SetTransform(wheel);
    assets.DrawSprite(dc, SpriteId::ItemQuickslot_Wash,
        D2D1::RectF(-kRingBox * 0.5f, -kRingBox * 0.5f, kRingBox * 0.5f, kRingBox * 0.5f));
    // [GameCSS] itemquickslotview2.css:257-264 .quickslot-item-equipped-bg* 232x165 与 :245,248-255 .quickslot-item-focus-bg-8-* 232x152：
    // 精灵以格中心为中心（self-center）并按 rotate-z 旋转；游戏的第 i 格位于 (i+1)*45°（第 7 格为 0°），此处第 0 格位于 0°，八个位置相同。
    // [GameCSS] itemquickslotview2.css:257-264 .quickslot-item-equipped-bg* 232x165 and :245,248-255 .quickslot-item-focus-bg-8-* 232x152:
    // sprites are centered on the slot (self-center) and turned by rotate-z; the game's slot i sits at (i+1)*45deg (slot 7 at 0deg), here slot 0 is at 0deg, the same eight positions.
    const auto plate = D2D1::RectF(-116.0f, -kSlotRadius - 82.5f, 116.0f, -kSlotRadius + 82.5f);
    const auto focus = D2D1::RectF(-116.0f, -kSlotRadius - 76.0f, 116.0f, -kSlotRadius + 76.0f);
    const auto slotPivot = D2D1::Point2F(0.0f, -kSlotRadius);
    for (std::size_t i = 0; i < kRingSlots; ++i) {
        const bool occupied = i < count;
        const bool hovered = occupied && static_cast<int>(i) == m_hovered;
        // [GameSeq] 聚焦格以格中心为原点按 ani-select 关键帧缩放，底板淡出、聚焦扇区淡入。
        // [GameSeq] The focused slot scales about its own centre per the ani-select keyframes, the plate fading out as the focus segment fades in.
        const float slotScale = hovered ? focusScale : 1.0f;
        dc->SetTransform(D2D1::Matrix3x2F::Scale(slotScale, slotScale, slotPivot) *
                         D2D1::Matrix3x2F::Rotation(slotAngle * static_cast<float>(i)) * wheel);
        // [GameCSS] itemquickslotview2.css:126 空槽以 0.3 透明度的类别图示意；这里空格以 40% 透明度的底板显示。
        // [GameCSS] itemquickslotview2.css:126 marks empty slots with a category image at 0.3 opacity; here an empty slot is the plate at 40%.
        const float plateOpacity = !occupied ? 0.4f : hovered ? 1.0f - focusAlpha : 1.0f;
        if (plateOpacity > 0.0f) assets.DrawSprite(dc, SpriteId::Quickslot_Segment, plate, plateOpacity);
        if (hovered && focusAlpha > 0.0f) assets.DrawSprite(dc, SpriteId::Quickslot_SegmentFocus, focus, focusAlpha);
    }
    dc->SetTransform(wheel);
    // [GameCSS] itemquickslotview2.css:112 .quickslot-item-image-changeablereserveslot：空槽在格心画 105x105 类别箭头、opacity 0.3；
    // 该元素位于只做居中的 wrap（:166,355 无 rotate-z），所以箭头在游戏里始终正立，不随格位旋转。
    // [GameCSS] itemquickslotview2.css:112 .quickslot-item-image-changeablereserveslot: empty slots draw the 105x105 category arrow at the slot centre with opacity 0.3;
    // the element sits in a centring-only wrap (:166,355, no rotate-z), so in game the arrow always stays upright and never follows the slot rotation.
    for (std::size_t i = count; i < kRingSlots; ++i) {
        const auto arrowCenter = Polar(kSlotRadius, step * static_cast<float>(i));
        assets.DrawSprite(dc, SpriteId::ItemQuickslot_CategoryArrow,
            D2D1::RectF(arrowCenter.x - 52.5f, arrowCenter.y - 52.5f,
                       arrowCenter.x + 52.5f, arrowCenter.y + 52.5f), 0.3f);
    }
    for (std::size_t i = 0; i < count; ++i) {
        const bool hovered = static_cast<int>(i) == m_hovered;
        const float mid = step * static_cast<float>(i);
        const auto& slice = m_slices[i];
        const auto center = Polar(kSlotRadius, mid);
        const float chord = 2.0f * kSlotRadius * std::sin(step * 0.5f);
        const float width = std::clamp(chord - 18.0f, 70.0f, 170.0f);
        // [GameCSS] cdcommon_font.css:26 扇区标签 19px #f6f0f0；itemquickslotview2.css:326 聚焦时切 #ffd9a8 并加 1px #18181866 描边。
        // [GameCSS] cdcommon_font.css:26 slice labels are 19px #f6f0f0; itemquickslotview2.css:326 turns the focused label #ffd9a8 with a 1px #18181866 stroke.
        const bool fixed = slice.kind != RadialSliceKind::Mod && slice.kind != RadialSliceKind::Item;
        ID2D1Brush* titleBrush = hovered ? static_cast<ID2D1Brush*>(theme.SliceFocus()) :
            fixed ? static_cast<ID2D1Brush*>(theme.WhiteSoft()) : static_cast<ID2D1Brush*>(theme.White());
        const float titleY = slice.value.empty() && slice.gauge < 0.0f ? center.y : center.y - 13.0f;
        const auto titleRect = D2D1::RectF(center.x - width * 0.5f, titleY - 13.0f, center.x + width * 0.5f, titleY + 13.0f);
        const auto title = Ellipsize(theme, slice.title, m_fmtTitle.Get(), width);
        // [GameSeq] 标签随聚焦格一起缩放，与底板共用同一关键帧。
        // [GameSeq] The label scales with the focused slot, sharing the plate's keyframes.
        const float textScale = hovered ? focusScale : 1.0f;
        dc->SetTransform(D2D1::Matrix3x2F::Scale(textScale, textScale, center) * wheel);
        if (hovered) theme.DrawTextStroked(dc, title, m_fmtTitle.Get(), titleRect, titleBrush, false);
        else theme.DrawTextShadowed(dc, title, m_fmtTitle.Get(), titleRect, titleBrush);
        if (!slice.value.empty()) {
            // [GameCSS] cdcommon_font.css:34 数值 17px #f6f0f0，聚焦不改变颜色。
            // [GameCSS] cdcommon_font.css:34 values are 17px #f6f0f0 and keep their colour when focused.
            theme.DrawTextShadowed(dc, Ellipsize(theme, slice.value, m_fmtValue.Get(), width), m_fmtValue.Get(),
                D2D1::RectF(center.x - width * 0.5f, center.y + 1.0f, center.x + width * 0.5f, center.y + 25.0f), theme.White());
        }
        if (slice.gauge >= 0.0f) {
            // [GameCSS] gauge.css .common-gauge-bar-wrap：5px 高的数值条。
            // [GameCSS] gauge.css .common-gauge-bar-wrap: a 5px value gauge.
            const float gw = std::min(90.0f, width - 10.0f);
            const auto track = D2D1::RectF(center.x - gw * 0.5f, center.y + 29.0f, center.x + gw * 0.5f, center.y + 34.0f);
            dc->FillRectangle(track, theme.GaugeBack());
            dc->FillRectangle(D2D1::RectF(track.left, track.top, track.left + gw * slice.gauge, track.bottom),
                hovered ? static_cast<ID2D1Brush*>(theme.Gold()) : static_cast<ID2D1Brush*>(theme.GaugeFill()));
            dc->DrawRectangle(track, theme.GaugeBorder(), 1.0f);
        }
    }
    // [GameHTML] itemquickslotview2.html:129、quickslotitem.thtml:114-126：指针线从中心指向输入方向，绘制在中心提示之下。
    // [GameHTML] itemquickslotview2.html:129, quickslotitem.thtml:114-126: the cursor line points from the center toward the input direction, below the center tooltip.
    const float cursorLength = std::sqrt(m_cursorX * m_cursorX + m_cursorY * m_cursorY);
    if (m_open && cursorLength >= 1.0f) {
        const float degrees = std::atan2(m_cursorY, m_cursorX) * 180.0f / std::numbers::pi_v<float>;
        const auto ray = D2D1::Matrix3x2F::Rotation(degrees) * wheel;
        // [GameCSS] itemquickslotview2.css:474 .radial-cursor-line max-line-distance 100：线长即指针距离，上限 100px。
        // [GameCSS] itemquickslotview2.css:474 .radial-cursor-line max-line-distance 100: the line is the pointer distance, capped at 100px.
        const float length = std::min(cursorLength, kCursorLineMaxLength);
        dc->SetTransform(ray);
        assets.DrawBitmapHead(dc, assets.RadialCursorLine(),
            D2D1::RectF(0.0f, -kCursorLineHeight * 0.5f, length, kCursorLineHeight * 0.5f), kCursorLineTileWidth);
        // [GameCSS] itemquickslotview2.css:476-477 .radial-cursor-tip left 97%、25px；.cpp-enter-slot 换用 cd_common_queickslot_cursor_arrow。
        // [GameCSS] itemquickslotview2.css:476-477 .radial-cursor-tip sits at 97% with 25px; .cpp-enter-slot swaps in cd_common_queickslot_cursor_arrow.
        const float tipX = length * 0.97f;
        assets.DrawBitmapHead(dc, m_hovered >= 0 ? assets.RadialCursorArrow() : assets.RadialCursorTip(),
            D2D1::RectF(tipX - kCursorTipSize * 0.5f, -kCursorTipSize * 0.5f,
                       tipX + kCursorTipSize * 0.5f, kCursorTipSize * 0.5f));
        dc->SetTransform(wheel);
        // [GameCSS] itemquickslotview2.css:475 .radial-cursor-center 12px，居中于轮盘中心。
        // [GameCSS] itemquickslotview2.css:475 .radial-cursor-center is 12px, centred on the wheel.
        assets.DrawBitmapHead(dc, assets.RadialCursorPoint(),
            D2D1::RectF(-kCursorPointSize * 0.5f, -kCursorPointSize * 0.5f,
                       kCursorPointSize * 0.5f, kCursorPointSize * 0.5f));
    }
    // [GameCSS] itemquickslotview2.css:55,58,59 .quickslot-tooltip-wrap：中心提示（270px 宽）显示悬停项名称（28px），名称与数值之间为 250px 渐隐装饰线。
    // [GameCSS] itemquickslotview2.css:55,58,59 .quickslot-tooltip-wrap: the center tooltip (270px wide) shows the hovered name at 28px with a 250px fading rule between name and value.
    std::string title, body, header;
    if (m_hovered >= 0 && static_cast<std::size_t>(m_hovered) < count) {
        const auto& slice = m_slices[static_cast<std::size_t>(m_hovered)];
        title = slice.title;
        if (slice.kind == RadialSliceKind::Mod) {
            body = slice.value;
            if (!slice.detail.empty()) body += (body.empty() ? "" : "  |  ") + slice.detail;
        } else if (slice.kind == RadialSliceKind::Item) {
            body = slice.value;
            header = m_modTitle;
        } else {
            header = m_modTitle;
        }
    } else if (m_level == 2) {
        title = m_modTitle;
        if (m_entries.empty()) body = I18nManager::Instance().GetText("cmm_radial_empty", "No quick settings");
        else if (m_modUnsaved) body = I18nManager::Instance().GetText("cmm_radial_unsaved", "Unsaved changes");
    } else {
        title = I18nManager::Instance().GetText("cmm_radial_title", "Quick Menu");
    }
    const float textW = 250.0f;
    // [GameCSS] cdcommon_font.css:34 17px #acacac：上方模组上下文行。
    // [GameCSS] cdcommon_font.css:34 17px #acacac: the mod context line above the name.
    if (!header.empty())
        theme.DrawTextShadowed(dc, Ellipsize(theme, header, m_fmtValue.Get(), textW), m_fmtValue.Get(),
            D2D1::RectF(-textW * 0.5f, -78.0f, textW * 0.5f, -54.0f), theme.TextDim());
    // [GameCSS] itemquickslotview2.css:58 .quickslot-center-tooltip-name font-title-sub 28px #f6f0f0。
    // [GameCSS] itemquickslotview2.css:58 .quickslot-center-tooltip-name uses font-title-sub at 28px #f6f0f0.
    if (!title.empty())
        theme.DrawTextShadowed(dc, Utf8ToWide(title), m_fmtCenterTitle.Get(),
            D2D1::RectF(-textW * 0.5f, -52.0f, textW * 0.5f, body.empty() ? 30.0f : 8.0f), theme.White());
    if (!body.empty()) {
        // [GameCSS] itemquickslotview2.css:59 #QuickItemTooltipCenterLine 250x1、mask-gradient-width 100px、上下 margin 各 7px；
        // [GameCSS] cdcommon.css:46 .common-decoline-noise 以 noise_02_alpha 按 128px 平铺、#f6f0f0 正片叠底、opacity 0.05。
        // [GameCSS] itemquickslotview2.css:59 #QuickItemTooltipCenterLine is 250x1 with mask-gradient-width 100px and 7px margins;
        // [GameCSS] cdcommon.css:46 .common-decoline-noise tiles noise_02_alpha at 128px over #f6f0f0 with opacity 0.05.
        assets.DrawNativeGlow(dc, OverlayAssets::NativeGlow::ItemTooltipLine,
            D2D1::RectF(-textW * 0.5f, 9.0f, textW * 0.5f, 10.0f), shader::NativeTextureOpacity(0.05f));
        theme.DrawTextShadowed(dc, Utf8ToWide(body), m_fmtCenterBody.Get(),
            D2D1::RectF(-textW * 0.5f, 12.0f, textW * 0.5f, 58.0f), theme.White());
    }
    // [GameCSS] 分页点：当前页金色，其余灰色，黑色外框。
    // [GameCSS] Page dots: the current page in gold, others gray, with black outlines.
    if (m_pageCount > 1) {
        const float spacing = 14.0f;
        const float x0 = -spacing * static_cast<float>(m_pageCount - 1) * 0.5f;
        for (std::size_t p = 0; p < m_pageCount; ++p) {
            const auto dot = D2D1::Ellipse(D2D1::Point2F(x0 + spacing * static_cast<float>(p), 78.0f), 4.0f, 4.0f);
            dc->FillEllipse(dot, p == m_page ? static_cast<ID2D1Brush*>(theme.Gold()) : static_cast<ID2D1Brush*>(theme.DotGray()));
            dc->DrawEllipse(dot, theme.PureBlack(), 1.0f);
        }
    }
    dc->SetAntialiasMode(previousAntialias);
    dc->SetTransform(base);
    if (layer) dc->PopLayer();
    dc->SetTransform(previous);
}

// 每帧绘制轮盘：收集与菜单相同的输入快照（独立弹窗占用时跳过），推进状态机后绘制轮盘与光标。
// Per-frame radial pass: gather the same input snapshot as the menu (skipped while a standalone dialog owns input), advance the state machine, then draw the wheel and cursor.
bool UiController::RenderRadial(ID2D1RenderTarget* dc, float screenWidth, float screenHeight, const std::string& language) {
    if (!m_radial.IsVisible()) return false;
    if (!dc || screenWidth <= 0.0f || screenHeight <= 0.0f) return true;
    m_theme.EnsureResources(dc, m_dwriteFactory, m_selfModule, language);
    auto& input = OverlayInput::Instance();
    float clientW = screenWidth, clientH = screenHeight;
    RECT client{};
    if (const auto window = input.GetAttachedWindow(); window && IsWindow(window) && GetClientRect(window, &client) &&
        client.right > 0 && client.bottom > 0) {
        clientW = static_cast<float>(client.right);
        clientH = static_cast<float>(client.bottom);
    }
    const auto vp = ComputeViewportMetrics(screenWidth, screenHeight, clientW, clientH);
    const auto config = HostConfigStore::Instance().GetSnapshot();
    const auto device = config.force_gamepad_ui ? InputDevice::Gamepad : input.GetActiveDevice();
    RadialInput frame;
    frame.blocked = m_dialogBlocking || ModRegistry::Instance().GetActiveDialog() != nullptr;
    // 完整菜单同时打开时由菜单消费输入，轮盘只完成淡出。
    // When the full menu is open at the same time it consumes input and the radial only finishes its fade.
    if (!frame.blocked && m_radial.IsOpen() && !Overlay::Instance().IsOpen() && !Overlay::Instance().IsClosing()) {
        frame.actions = input.ConsumePendingActions();
        input.ConsumeShortcutPresses();
        frame.mouse = input.GetMouseStateAndClearEvents();
        frame.mouse.x = vp.ScreenToVirtualX(frame.mouse.x);
        frame.mouse.y = vp.ScreenToVirtualY(frame.mouse.y);
    }
    frame.triggerHeld = input.IsRadialTriggerHeld();
    const auto stick = input.GetRadialStick();
    frame.stickX = stick.x;
    frame.stickY = stick.y;
    frame.gamepad = device == InputDevice::Gamepad;
    const ULONGLONG now = GetTickCount64();
    const bool visible = m_radial.Update(frame, language, vp, now);
    if (!visible) return false;
    m_radial.Render(dc, m_theme, m_dwriteFactory, vp, language, now);
    if (m_radial.IsOpen() && !frame.blocked && frame.mouse.valid) {
        // [GameHTML] gamecursorscreenwidget.css:1：光标最后绘制。
        // [GameHTML] gamecursorscreenwidget.css:1: the cursor is drawn last.
        RenderContext ctx{};
        ctx.dc = dc;
        ctx.theme = &m_theme;
        ctx.model = &m_model;
        ctx.viewport = vp;
        ctx.device = device;
        ctx.forceShowCursor = config.force_gamepad_ui || config.virtual_gamepad_overlay;
        ctx.mouseValid = true;
        ctx.mouseX = frame.mouse.x;
        ctx.mouseY = frame.mouse.y;
        D2D1_MATRIX_3X2_F previous{};
        dc->GetTransform(&previous);
        dc->SetTransform(D2D1::Matrix3x2F::Scale(vp.scale, vp.scale) * D2D1::Matrix3x2F::Translation(vp.originX, vp.originY));
        Widgets::RenderCursor(ctx);
        dc->SetTransform(previous);
    }
    return true;
}

} // namespace cmm::ui
