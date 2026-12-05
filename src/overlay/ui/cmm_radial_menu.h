#pragma once

#include "cmm_ui_theme.h"
#include "cmm_ui_model.h"
#include "../cmm_overlay_input.h"
#include "../../mod_discovery/cmm_registry.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <windows.h>
#include <wrl/client.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

// 本文件：原生轮盘快捷菜单，第一层为用户添加的模组或控件，第二层为模组快速设置。
// This file: native radial quick menu with user-added mods or controls at the root and quick settings inside a mod.

namespace cmm::ui {

// 扇区种类
// Slice kind
enum class RadialSliceKind : std::uint8_t { Mod, Item };

// 单个扇区：保存身份键，应用修改时按身份重新查找，避免轮盘打开期间目标变化。
// One slice: keeps identity keys and re-resolves them at apply time, since the target may change while the ring is open.
struct RadialSlice {
    RadialSliceKind kind = RadialSliceKind::Mod;
    std::string mod_id;
    std::string tab_key;
    std::string item_key;
    std::string title;
    std::string value;
    std::string detail;
    CrimsonControlType control = CRIMSON_CONTROL_TOGGLE;
    float gauge = -1.0f;
    bool checked = false;
    std::size_t optionCount = 0;
    std::size_t optionIndex = 0;
    std::shared_ptr<const ItemIcon> icon;
};

// 每帧输入快照（鼠标为 1080p 虚拟坐标，摇杆 Y 轴向上为正），单测可直接构造。
// Per-frame input snapshot (mouse in 1080p virtual coordinates, stick Y up); unit tests construct it directly.
struct RadialInput {
    std::vector<OverlayAction> actions;
    MouseState mouse{};
    float stickX = 0.0f;
    float stickY = 0.0f;
    bool triggerHeld = false;
    bool gamepad = false;
    bool blocked = false;
};

class RadialMenu {
public:
    // [GameCSS] quickslotitem.css:27 .quickslot-item-list-8：与游戏物品轮盘相同的固定 8 格环，空格按空槽绘制。
    // [GameCSS] quickslotitem.css:27 .quickslot-item-list-8: a fixed 8-slot ring like the game's item wheel; unused slots draw as empty slots.
    static constexpr std::size_t kRingSlots = 8;
    // [GameHTML] itemlist.thtml:88-106 RadialPageList：翻页提示独立于八个物品槽，保存和返回同样使用独立按键提示。
    // [GameHTML] itemlist.thtml:88-106 RadialPageList: paging lives outside the eight item slots, as do Save and Back keyguides.
    static constexpr std::size_t kMaxSlices = kRingSlots;
    // [GameCSS] templatecommon.css:1899 .quickslot-item-list-8 layout-radial-radius 224px：格中心半径。
    // [GameCSS] templatecommon.css:1899 .quickslot-item-list-8 layout-radial-radius 224px: slot center radius.
    static constexpr float kSlotRadius = 224.0f;
    // [GameCSS] templatecommon.css:1884 #QuikSlotTabbarBodyWrap width/height 650px：轮盘盒与环底暗盘尺寸。
    // [GameCSS] templatecommon.css:1884 #QuikSlotTabbarBodyWrap width/height 650px: wheel box and ring wash size.
    static constexpr float kRingBox = 650.0f;
    // [GameCSS] itemquickslotview2.css:472-477 .radial-cursor-line：9px 高指针线，端点由径向光标脚本的线宽决定。
    // [GameCSS] itemquickslotview2.css:472-477 .radial-cursor-line: a 9px pointer line whose endpoint is set by the radial cursor script.
    static constexpr float kCursorLineHeight = 9.0f;
    // [GameCSS] itemquickslotview2.css:476-477 .radial-cursor-tip 位于 left:97%，使用 25px 节点盒。
    // [GameCSS] itemquickslotview2.css:476-477 .radial-cursor-tip sits at left:97% in a 25px node box.
    static constexpr float kRadialCursorTipAnchor = .97f;
    // [GameCode] CrimsonDesert.exe RVA 0x128a1f7..0x128a368：鼠标与摇杆的光标线延伸到 100px。
    // [GameCode] CrimsonDesert.exe RVA 0x128a1f7..0x128a368: mouse and stick pointer lines extend to 100px.
    static constexpr float kCursorLineMaxLength = 100.0f;
    static constexpr float kCursorStickMaxLength = 100.0f;
    // [GameCSS] itemquickslotview2.css:474 .radial-cursor-line background-size 270px 9px：平铺贴图一格的宽度，线只画首段。
    // [GameCSS] itemquickslotview2.css:474 .radial-cursor-line background-size 270px 9px: the width of one tile; the line draws only its head.
    static constexpr float kCursorLineTileWidth = 270.0f;
    // [GameCSS] itemquickslotview2.css:475-477：中心点为 12px 填充盒，尖端为 25px 节点，尖端贴图占 20px。
    // [GameCSS] itemquickslotview2.css:475-477: a 12px filled center and a 25px tip node with a 20px tip image.
    static constexpr float kCursorPointSize = 12.0f;
    static constexpr float kCursorTipSize = 25.0f;
    struct CursorGeometry {
        D2D1_RECT_F line;
        D2D1_RECT_F tip;
        D2D1_RECT_F point;
    };
    // [GameCSS] itemquickslotview2.css:44-45 #QuickSlotCursorTip：left:100%，translate-x:-50%，translate-y:-45%。
    // [GameCSS] itemquickslotview2.css:44-45 #QuickSlotCursorTip: left:100%, translate-x:-50%, translate-y:-45%.
    static constexpr float kCursorTipCenterOffset = 12.5f;
    static constexpr float kCursorTipCenterY = -12.5f;
    // [GameCSS] itemquickslotview2.css:476-477 尖端与中心点文本盒使用 background-size:100%。
    // [GameCSS] itemquickslotview2.css:476-477 the tip and center dot text boxes use background-size:100%.
    static constexpr float kCursorSpriteSize = 20.0f;
    static constexpr float kCursorTipSpriteTop = 0.0f;
    static constexpr float kCursorArrowSpriteLeft = 0.0f;
    static constexpr float kCursorArrowSpriteTop = 0.0f;
    // [GameHTML] itemquickslotview2.html:123-135；itemquickslotview2.css:383-395：快速轮盘专属的 170px 紧凑提示区。
    // [GameHTML] itemquickslotview2.html:123-135; itemquickslotview2.css:383-395: the wheel's native 170px compact guide area.
    static constexpr float kRadialGuideWrapWidth = 170.0f;
    static constexpr float kRadialGuideWrapHeight = 40.0f;
    // [GameHTML] itemquickslotview2.html:124-134 #QuickSlotItemKeyGuide 位于 left:65px、bottom:-55px。
    // [GameHTML] itemquickslotview2.html:124-134 #QuickSlotItemKeyGuide uses left:65px and bottom:-55px.
    static constexpr float kQuickSlotGuideLeft = 65.0f;
    static constexpr float kQuickSlotGuideBottom = -55.0f;
    // [GameHTML] itemquickslotview2.html:125-126 左右选择提示位于 left:0 与 left:132px。
    // [GameHTML] itemquickslotview2.html:125-126 the two side prompts use left:0 and left:132px.
    static constexpr float kQuickSlotGuideSideLeft = 132.0f;
    // [GameCSS] itemquickslotview2.css:474-477 #c0a778 正片叠底：指针四件套的染色。
    // [GameCSS] itemquickslotview2.css:474-477 #c0a778 multiply: the tint of the four pointer parts.
    static constexpr float kCursorTintR = 192.0f / 255.0f;
    static constexpr float kCursorTintG = 167.0f / 255.0f;
    static constexpr float kCursorTintB = 120.0f / 255.0f;
    // 设计需要：无图标控件扇区的滑块轨道尺寸与纵向偏移（标题居上、数值与控件居下）。
    // Intentional design: track width and vertical offset for icon-less control slices (title above, value and control below).
    static constexpr float kGaugeWidth = 136.0f;
    static constexpr float kGaugeOffsetY = 30.5f;
    // [GameCSS] itemquickslotview2.css:167-170 focus_in：背景在 50ms 达 1.01、100ms 回 1；选项切换另用 :331-352 的 120ms 动画。
    // [GameCSS] itemquickslotview2.css:167-170 focus_in: the background reaches 1.01 at 50ms and 1 at 100ms; option changes use the separate 120ms animation at :331-352.
    static constexpr ULONGLONG kFocusMs = 117;
    static constexpr ULONGLONG kSelectMs = 120;
    // [GameCode] CrimsonDesert.exe RVA 0x128a1f7..0x128a21b (UIGamePlayControlCommon_RadialCursor):
    // [GameCode] CrimsonDesert.exe RVA 0x128a1f7..0x128a21b (UIGamePlayControlCommon_RadialCursor):
    // 鼠标中心死区判定为 dx*dx + dy*dy < 100.0（即半径 10px），而非 64px。
    // The native mouse center deadzone is dx*dx + dy*dy < 100.0 (radius 10 px), not 64 px.
    static constexpr float kMouseDeadzone = 10.0f;
    static constexpr float kStickDeadzone = 0.5f;
    // [GameSeq] itemquickslotview2.css:1-4 的 .cpp-show 与 .cpp-hide 分别指向 cd_seq_ui_itemquickslot_all_appear 与 all_disappear，
    // 两者 _endTimePiece 为 1199 与 659，每秒 3600 time piece（与 cmm_ui_native_motion.h 的弹窗同单位）→ 333ms 与 183ms。
    // [GameSeq] itemquickslotview2.css:1-4 points .cpp-show and .cpp-hide at cd_seq_ui_itemquickslot_all_appear and all_disappear,
    // whose _endTimePiece is 1199 and 659 at 3600 time pieces per second (the modal unit in cmm_ui_native_motion.h) -> 333 ms and 183 ms.
    static constexpr ULONGLONG kAppearMs = 333;
    static constexpr ULONGLONG kDisappearMs = 183;
    // [GameSeq] appear QuikSlotTabbarBodyWrap：_scale-x/_scale-y 0.85→1 至 960 piece（267ms，OutQuart），
    // _opacity 0→1 至 60 piece（17ms，线性），_opacity-weight 0→1 至 1140 piece（317ms，OutQuart）。
    // [GameSeq] appear QuikSlotTabbarBodyWrap: _scale-x/_scale-y 0.85->1 by piece 960 (267 ms, OutQuart),
    // _opacity 0->1 by piece 60 (17 ms, linear), _opacity-weight 0->1 by piece 1140 (317 ms, OutQuart).
    static constexpr float kAppearBoxScale = 0.85f;
    static constexpr ULONGLONG kAppearBoxScaleMs = 267;
    static constexpr ULONGLONG kAppearBoxOpacityMs = 17;
    static constexpr ULONGLONG kAppearBoxWeightMs = 317;
    // [GameSeq] disappear 同一节点：_scale-x/_scale-y 1→0.9 与 _opacity/_opacity-weight 1→0 都落在 0..600 piece（167ms，线性）。
    // [GameSeq] disappear on the same node: _scale-x/_scale-y 1->0.9 and _opacity/_opacity-weight 1->0 all run 0..600 pieces (167 ms, linear).
    static constexpr float kDisappearBoxScale = 0.9f;
    static constexpr ULONGLONG kDisappearBoxMs = 167;
    // [GameSeq] disappear UI_UIViewMaxSize._opacity 先保持 1 到 540 piece（150ms）再降到 0（600 piece，线性）。
    // [GameSeq] disappear UI_UIViewMaxSize._opacity holds 1 until piece 540 (150 ms) before falling to 0 by piece 600 (linear).
    static constexpr ULONGLONG kDisappearViewHoldMs = 150;

    RadialMenu() = default;
    ~RadialMenu() { ReleaseResources(); }
    RadialMenu(const RadialMenu&) = delete;
    RadialMenu& operator=(const RadialMenu&) = delete;

    // 方向到扇区：扇区 0 居中于正上方并顺时针排列；dx 向右、dy 向下；在死区内返回 -1。
    // Direction to slice: slice 0 is centered at 12 o'clock, clockwise; dx right, dy down; returns -1 inside the deadzone.
    static int SliceFromVector(float dx, float dy, std::size_t count, float deadzone) noexcept;
    // 按真实径向光标样式计算指针线、尖端贴图与中心点；长度为线端到中心的距离。
    // Compute native radial cursor line, tip image and center dot; length is the line endpoint distance from the center.
    static CursorGeometry CursorLayout(float length) noexcept;
    // 计算轮盘按键提示的紧凑屏幕布局；页签提示与底部提示分组保留独立命中区。
    // Compute compact radial keyguide screen layout, preserving separate hit areas for page and footer groups.
    static void LayoutRadialKeyguides(std::vector<KeyguideButton>& guides, float centerX, float centerY,
                                      float viewW, float viewH, bool gamepad, std::size_t pageGuideFirst,
                                      std::size_t pageGuideCount, std::size_t footerGuideCount);
    // 用 ViewportMetrics 安排提示并按动作识别页签与返回分组。
    // Arrange guides using ViewportMetrics and identify page and back groups by action.
    static void LayoutRadialKeyguides(std::vector<KeyguideButton>& guides, const ViewportMetrics& viewport,
                                      float centerX, float centerY, bool gamepad);
    // 只收录开关、按钮（无确认弹窗）、下拉、枚举按钮、滑块与数字；跳过只读、隐藏和 HIDE 标志的条目。
    // Only toggles, buttons (without confirmation), dropdowns, enum buttons, sliders and numbers qualify; read-only, hidden and HIDE-flagged items are skipped.
    static bool IsQuickActionable(const RegisteredSection& section, const RegisteredItem& item) noexcept;
    // 是否支持左右调节（开关、下拉、枚举、滑块、数字）。
    // Whether the control supports left and right adjustment (toggle, dropdown, enum, slider, number).
    static bool HasValueStep(CrimsonControlType type) noexcept;

    void Open(bool holdActive, ULONGLONG now);
    void Close(ULONGLONG now);
    // 立即隐藏（停止叠加层时使用），不播放动画与音效。
    // Hide immediately (used when the overlay stops) without animation or sound.
    void Reset() noexcept;
    bool IsOpen() const noexcept { return m_open; }
    bool IsVisible() const noexcept { return m_visible.load(std::memory_order_acquire); }
    // 轮盘内按下菜单开关键时请求打开完整菜单。
    // Pressing the menu toggle inside the radial requests the full menu.
    bool ConsumeMenuRequest() noexcept { const bool r = m_menuRequested; m_menuRequested = false; return r; }
    bool ConsumeAddRequest() noexcept { const bool r = m_addRequested; m_addRequested = false; return r; }

    int Level() const noexcept { return m_level; }
    std::size_t Page() const noexcept { return m_page; }
    std::size_t PageCount() const noexcept { return m_pageCount; }
    int Hovered() const noexcept { return m_hovered; }
    bool HoldActive() const noexcept { return m_holdActive; }
    const std::vector<RadialSlice>& Slices() const noexcept { return m_slices; }
    const std::string& ActiveModId() const noexcept { return m_modId; }

    // 推进一帧状态机；返回 false 表示淡出已结束、轮盘不再可见。
    // Advance the state machine by one frame; returns false once the fade-out finished and the radial is hidden.
    bool Update(const RadialInput& input, const std::string& lang, const ViewportMetrics& vp, ULONGLONG now);
    void Render(ID2D1RenderTarget* dc, const UiTheme& theme, IDWriteFactory* dwrite, const ViewportMetrics& vp,
                const std::string& lang, ULONGLONG now);
    void ReleaseResources();

#ifdef CMM_UNIT_TESTS
    friend struct RadialTestAccess;
#endif

private:
    void Rebuild(const std::string& lang);
    void Paginate();
    void EnterMod(const std::string& modId, const std::string& lang);
    void GoBack(const std::string& lang);
    void SetHovered(int index, ULONGLONG now, bool sound);
    void Rotate(int delta, ULONGLONG now);
    // 移动当前高亮条目在轮盘中的次序，成功后焦点跟随到新槽位。
    // Move the highlighted entry's order in the wheel and keep focus on its new slot on success.
    bool MoveHovered(int delta, const std::string& lang, ULONGLONG now);
    void ChangePage(int delta, ULONGLONG now);
    // 在按键操作实际执行时启动交互提示按压态。
    // Start interaction-guide press feedback only when a key action actually executes.
    void SetGuidePress(OverlayAction action, ULONGLONG now) noexcept;
    void Activate(int index, int direction, const std::string& lang, ULONGLONG now);
    bool ApplyItem(const RadialSlice& slice, int direction);
    bool SaveActiveMod();
    void DragSlider(float ratio);
    void FinishDrag();
    float Alpha(ULONGLONG now) const noexcept;
    float DimAlpha(ULONGLONG now) const noexcept;
    float BoxScale(ULONGLONG now) const noexcept;
    float HeaderAlpha(ULONGLONG now) const noexcept;
    float TooltipOpacity(ULONGLONG now) const noexcept;
    void UpdateTooltip(ULONGLONG now);
    void LayoutGuides(const UiTheme& theme, const ViewportMetrics& vp, const std::string& lang);
    void Dispatch(OverlayAction action, const std::string& lang, ULONGLONG now);
    void ResetPointer() noexcept;
    std::string SliceIdentity(int index) const;
    void EnsureFormats(IDWriteFactory* dwrite, const std::string& lang);
    std::wstring Ellipsize(const UiTheme& theme, const std::string& text, IDWriteTextFormat* format, float maxWidth);
    std::wstring WrapTwoLines(IDWriteFactory* dwrite, const std::string& text, IDWriteTextFormat* format, float maxWidth);
    std::wstring WrapMaxLines(IDWriteFactory* dwrite, const std::string& text, IDWriteTextFormat* format, float maxWidth,
                              std::uint32_t maxLines, const wchar_t* ellipsis);
    // 方向到已占用的格：空格与死区返回 -1。
    // Direction to an occupied slot: empty slots and the deadzone return -1.
    int OccupiedSlot(float dx, float dy, float deadzone) const noexcept;

    bool m_open = false;
    bool m_closing = false;
    std::atomic<bool> m_visible{false};
    bool m_holdActive = false;
    bool m_modifiedWhileHeld = false;
    bool m_menuRequested = false;
    bool m_addRequested = false;
    int m_level = 1;
    std::string m_modId;
    std::size_t m_page = 0;
    std::size_t m_pageCount = 1;
    int m_hovered = -1;
    ULONGLONG m_hoverTick = 0;
    ULONGLONG m_guidePressTick = 0;
    OverlayAction m_guidePressAction = OverlayAction::None;
    ULONGLONG m_openTick = 0;
    ULONGLONG m_closeTick = 0;
    float m_closeAlpha = 1.0f, m_closeDim = 1.0f, m_closeScale = 1.0f, m_closeHeader = 1.0f;
    float m_startAlpha = 0.0f, m_startDim = 0.0f, m_startScale = kAppearBoxScale, m_startHeader = 0.0f;
    ULONGLONG m_valueTick = 0;
    std::string m_valueIdentity;
    int m_valueDirection = 1;
    // [GameCSS] itemquickslotview2.css:51-53 的中心说明独立淡入淡出，离开槽时保留上一条内容直到淡出结束。
    // [GameCSS] itemquickslotview2.css:51-53 fades the center tooltip independently, retaining the previous content until its exit ends.
    std::string m_tooltipIdentity;
    RadialSlice m_tooltipSlice;
    bool m_tooltipActive = false;
    ULONGLONG m_tooltipTick = 0;
    float m_tooltipStartOpacity = 0.0f;
    bool m_gamepad = false;
    bool m_mouseValid = false;
    bool m_blocked = false;
    bool m_awaitPointerMotion = false;
    float m_lastMouseX = 0.0f, m_lastMouseY = 0.0f;
    float m_lastStickX = 0.0f, m_lastStickY = 0.0f;
    float m_wheelRemainder = 0.0f;
    std::vector<KeyguideButton> m_guides;
    bool m_dragging = false, m_dragChanged = false;
    RadialSlice m_dragSlice;
    float m_dragLeft = 0.0f;
    std::uint64_t m_revision = 0;
    std::uint64_t m_entriesRevision = 0;
    std::string m_lang;
    bool m_dirty = true;
    std::vector<RadialSlice> m_entries;
    std::vector<RadialSlice> m_fixed;
    std::vector<RadialSlice> m_slices;
    std::string m_modTitle;
    bool m_modUnsaved = false;

    // 指针线：相对轮盘中心的方向（虚拟坐标），长度为 0 时不绘制。
    // Cursor line: direction from the wheel center (virtual coordinates); not drawn while its length is 0.
    float m_cursorX = 0.0f;
    float m_cursorY = 0.0f;

    // 绘制资源：文字格式按语言与字体缓存。
    // Render resources: text formats cached per language and font.
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtTitleWrap;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtTitleBottom;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtValue;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtCenterTitle;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtCenterBody;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmtHeader;
    std::string m_fmtLang;
    std::wstring m_fmtFamily;
    IDWriteFontCollection* m_fmtCollection = nullptr;
    std::unordered_map<std::wstring, std::wstring> m_ellipsized;
    struct CachedIcon {
        std::shared_ptr<const ItemIcon> source;
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
    };
    std::unordered_map<const ItemIcon*, CachedIcon> m_icons;
    ID2D1RenderTarget* m_iconTarget = nullptr;
};

} // namespace cmm::ui
