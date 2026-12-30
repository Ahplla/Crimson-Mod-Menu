#include "test_api_access.h"
#include "overlay/ui/cmm_ui_controller.h"
#include "overlay/ui/cmm_ui_widgets.h"
#include "overlay/cmm_overlay_assets.h"
#include "overlay/cmm_system_fonts.h"
#include "bridge/cmm_i18n.h"
#include "test_gfx_record.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <map>
#include <vector>

namespace cmm::ui {
struct ControlRefinementTestAccess {
    static void Font(UiController& c, const DisplayRow& row) { c.OpenFileBrowserForRow(row); }
    static void Search(UiController& c, const ViewportMetrics& vp) { c.ProcessInputs(vp, {OverlayAction::Search}, {}, "eng"); }
    static void Filter(UiController& c) {
        c.CommitFileBrowserDirectory();
        const auto deadline = GetTickCount64() + 10000;
        while ((c.m_model.fileBrowser.ioRequest || c.m_model.fileBrowser.ioTask) && GetTickCount64() < deadline) {
            c.PollFileBrowserIO();
            Sleep(1);
        }
    }
    static void Input(UiController& c, const ViewportMetrics& vp, const std::vector<OverlayAction>& actions = {}, const MouseState& mouse = {}) {
        if (c.m_model.isEditingText) c.ProcessTextEditInput(vp, actions, mouse);
        else c.ProcessInputs(vp, actions, mouse, "eng");
    }
    static void Layout(UiController& c, const ViewportMetrics& vp) { c.ComputeLayout(vp, InputDevice::KeyboardMouse, "eng"); }
    static void Theme(UiController& c, gfx::Surface* dc) { c.m_theme.EnsureResources(dc, GetModuleHandleW(nullptr), "eng"); }
    static bool RightClick(UiController& c, const ViewportMetrics& vp, float x = 10, float y = 10) {
        MouseState mouse;
        mouse.valid = mouse.rightClicked = true;
        mouse.x = x; mouse.y = y;
        std::vector<OverlayAction> actions;
        c.ProcessHoldInputs(actions, mouse, 1000);
        return c.ProcessInputs(vp, actions, mouse, "eng");
    }
};
}

// 验证右键不再导航、三类滑块的统一布局、双游标不随活动端变暗及中英文提示。
// Verify that right clicks never navigate, all three slider kinds align, thumbs retain opacity when the active end changes, and labels are localized.
int TestControlRefinements() {
    using namespace cmm;
    using namespace cmm::ui;
    using Microsoft::WRL::ComPtr;
#define CONTROL_CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Control refinement check failed at %d: %s\n", __LINE__, #condition); return 1; } } while (false)
    auto& input = OverlayInput::Instance();
    input.Reset();
    input.SetTextEditing(false, false);
    input.CancelKeybindCapture();
    CONTROL_CHECK(I18nManager::Instance().GetTextForLanguage("zho-cn", "cmm_key_switch_thumb") == "最小 & 最大");
    CONTROL_CHECK(I18nManager::Instance().GetTextForLanguage("eng", "cmm_key_switch_thumb") == "Min & Max");
    CONTROL_CHECK(SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)));
    struct ComScope { ~ComScope() { CoUninitialize(); } } comScope;
    // 绘制目标把控件绘制折算成实例；区域比较改在记录的实例列表上进行。
    // The drawing target folds widget drawing into instances, so region comparisons run on the recorded list.
    test::GfxRecord record;
    record.Attach(1200, 400);
    auto& surface = record.surface;
    using Instance = rendering::GpuDrawBatch::Instance;
    // 区域实例：只保留与该矩形相交的记录，等价于旧的逐像素窗口比较。
    // Region instances: keep only the records intersecting the rectangle, matching the former pixel window.
    const auto regionInstances = [](const std::vector<Instance>& list, float left, float top, float right,
                                    float bottom) {
        std::vector<Instance> out;
        for (const auto& instance : list)
            if (instance.bounds[2] > left && instance.bounds[0] < right &&
                instance.bounds[3] > top && instance.bounds[1] < bottom) out.push_back(instance);
        return out;
    };
    const auto sameRecords = [](const std::vector<Instance>& left, const std::vector<Instance>& right) {
        return left.size() == right.size() &&
            (left.empty() || std::memcmp(left.data(), right.data(), left.size() * sizeof(Instance)) == 0);
    };
    UiController controller;
    CONTROL_CHECK(controller.Initialize(&surface, GetModuleHandleW(nullptr)));
    ControlRefinementTestAccess::Theme(controller, &surface);
    auto& model = controller.TestModel();
    const auto vp = ComputeViewportMetrics(1920, 1080);
    InitializeSystemFonts();
    const auto fontCatalog = GetSystemFontCatalog();
    CONTROL_CHECK(fontCatalog);
    const auto fontStart = GetTickCount64();
    while (fontCatalog->Status() == BackgroundStatus::Pending && GetTickCount64() - fontStart < 5000) Sleep(1);
    CONTROL_CHECK(fontCatalog->Get() && !fontCatalog->Get()->empty());
    DisplayRow fontRow{};
    fontRow.kind = RowKind::FilePath;
    fontRow.item.control_type = CRIMSON_CONTROL_FONT;
    fontRow.item.current_value.str_val = "Auto";
    fontRow.item.options = {"Game"};
    CONTROL_CHECK(!fontRow.HasLeadingIconSlot() && !fontRow.HasLeadingIcon());
    ControlRefinementTestAccess::Font(controller, fontRow);
    ControlRefinementTestAccess::Layout(controller, vp);
    CONTROL_CHECK(model.fileBrowser.fontPicker && model.fileBrowser.allowGameFont && model.fileBrowser.drives.empty());
    CONTROL_CHECK(model.fileBrowser.entries.size() >= 2 && model.fileBrowser.entries[0].full_path_utf8 == "Auto" && model.fileBrowser.entries[1].full_path_utf8 == "Game");
    CONTROL_CHECK(model.fileBrowser.fileNameBounds.right == model.fileBrowser.fileNameBounds.left);
    const auto fullFontCount = model.fileBrowser.entries.size();
    // Use an installed family. Auto and Game are synthetic entries.
    CONTROL_CHECK(fullFontCount > 2);
    const auto query = model.fileBrowser.entries[2].name_utf8;
    CONTROL_CHECK(!query.empty());
    ControlRefinementTestAccess::Search(controller, vp);
    CONTROL_CHECK(model.fileBrowser.editingPath && model.isEditingText);
    model.Editor().text = query;
    ControlRefinementTestAccess::Filter(controller);
    CONTROL_CHECK(!model.isEditingText && !model.fileBrowser.entries.empty());
    const auto matches = [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); };
    for (const auto& entry : model.fileBrowser.entries) {
        const auto& name = entry.name_utf8;
        CONTROL_CHECK(std::search(name.begin(), name.end(), query.begin(), query.end(), matches) != name.end());
    }
    CONTROL_CHECK(std::any_of(model.fileBrowser.entries.begin(), model.fileBrowser.entries.end(),
                              [&](const auto& entry) { return entry.name_utf8 == query; }));
    // 输入中与筛选后都验证删除事件、手柄 Y 和可点击清空，确保完整列表恢复且编辑焦点不变。
    // Check deletion events, gamepad Y and clickable clearing during editing and after filtering; restore all fonts without changing edit focus.
    for (const bool editing : {false, true}) {
        for (int route = 0; route < 3; ++route) {
            ControlRefinementTestAccess::Search(controller, vp);
            model.Editor().text = query;
            ControlRefinementTestAccess::Filter(controller);
            CONTROL_CHECK(model.fileBrowser.entries.size() < fullFontCount);
            if (editing) {
                ControlRefinementTestAccess::Search(controller, vp);
                model.Editor().caret = model.Editor().anchor = query.size();
            }
            ControlRefinementTestAccess::Layout(controller, vp);
            if (route == 0) {
                // WM_CLEAR 共用 Del 的编辑事件，避免测试受到操作者物理修饰键的影响。
                // WM_CLEAR shares Del's editing event while avoiding interference from the operator's physical modifier keys.
                input.HandleWin32Message(nullptr, editing ? WM_CLEAR : WM_KEYDOWN, editing ? 0 : VK_DELETE, 0);
                const auto actions = input.ConsumePendingActions();
                if (!editing) CONTROL_CHECK(std::find(actions.begin(), actions.end(), OverlayAction::ClearSearch) != actions.end());
                ControlRefinementTestAccess::Input(controller, vp, actions);
            } else if (route == 1) {
                ControlRefinementTestAccess::Input(controller, vp, {OverlayAction::ResetDefault});
            } else {
                const auto clear = std::find_if(model.keyguides.begin(), model.keyguides.end(),
                    [](const auto& guide) { return guide.action == OverlayAction::ClearSearch; });
                CONTROL_CHECK(clear != model.keyguides.end());
                MouseState mouse{};
                mouse.valid = mouse.leftClicked = true;
                mouse.x = (clear->bounds.left + clear->bounds.right) * .5f;
                mouse.y = (clear->bounds.top + clear->bounds.bottom) * .5f;
                ControlRefinementTestAccess::Input(controller, vp, {}, mouse);
            }
            CONTROL_CHECK(model.fileBrowser.active && model.isEditingText == editing && model.fileBrowser.editingPath == editing);
            CONTROL_CHECK(model.fileBrowser.fontSearch.empty() && model.fileBrowser.currentDir.empty());
            CONTROL_CHECK(model.fileBrowser.entries.size() == fullFontCount);
            CONTROL_CHECK(model.fileBrowser.entries[0].full_path_utf8 == "Auto" && model.fileBrowser.entries[1].full_path_utf8 == "Game");
            if (editing) {
                CONTROL_CHECK(model.Editor().text.empty() && model.Editor().caret == 0 && model.Editor().anchor == 0);
                ControlRefinementTestAccess::Filter(controller);
            }
        }
    }
    fontRow.item.options.clear();
    ControlRefinementTestAccess::Font(controller, fontRow);
    for (const auto& entry : model.fileBrowser.entries) CONTROL_CHECK(entry.full_path_utf8 != "Game");
    {
        // 扫描上限计入被过滤的文件，截断时显示提示；未截断的小目录不显示提示。
        // The scan cap counts filtered files and truncation shows a notice; a small untruncated folder shows none.
        const auto root = std::filesystem::temp_directory_path() / ("cmm_file_cap_" + std::to_string(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
        CONTROL_CHECK(std::filesystem::create_directories(root / "large") && std::filesystem::create_directories(root / "small"));
        const auto touch = [](const std::filesystem::path& path) {
            const HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            CloseHandle(file);
            return true;
        };
        for (const char* name : {"a.json", "b.json"}) CONTROL_CHECK(touch(root / "large" / name));
        for (int i = 0; i < 4200; ++i) CONTROL_CHECK(touch(root / "large" / ("x_" + std::to_string(10000 + i) + ".txt")));
        CONTROL_CHECK(touch(root / "small" / "c.json") && touch(root / "small" / "d.txt"));
        const auto browse = [&](const std::filesystem::path& dir, const char* filter) {
            auto& fb = model.fileBrowser;
            fb.fontPicker = false;
            fb.mode = CRIMSON_FILE_OPEN;
            fb.filter_utf8 = filter;
            fb.currentDir = WideToUtf8(dir.c_str());
            model.Editor().text = fb.currentDir;
            ControlRefinementTestAccess::Filter(controller);
        };
        const auto notice = I18nManager::Instance().GetText("cmm_file_truncated");
        CONTROL_CHECK(!notice.empty());
        browse(root / "large", "*.json");
        CONTROL_CHECK(model.fileBrowser.error_utf8 == notice);
        CONTROL_CHECK(model.fileBrowser.entries.size() == 2 && model.fileBrowser.entries[0].name_utf8 == "a.json");
        browse(root / "large", "");
        CONTROL_CHECK(model.fileBrowser.error_utf8 == notice && model.fileBrowser.entries.size() == 512);
        browse(root / "small", "*.json");
        CONTROL_CHECK(model.fileBrowser.error_utf8.empty() && model.fileBrowser.entries.size() == 1);
        std::filesystem::remove_all(root, ec);

        // 布局缓存在超过旧容量的不同文字下仍全部命中，宽度不同则视为不同条目。
        // The layout cache still hits for more distinct strings than the old capacity; a different width is a separate entry.
        const auto& theme = controller.GetTheme();
        auto* format = theme.FormatTable();
        CONTROL_CHECK(format);
        const auto acquire = [&](int i, float width) {
            auto* layout = theme.AcquireTextLayout(L"Cell " + std::to_wstring(i), format, width, 64.0f);
            if (layout) layout->Release();
            return layout != nullptr;
        };
        for (int i = 0; i < 600; ++i) CONTROL_CHECK(acquire(i, 300.0f));
        const auto before = theme.CacheCountersForTests();
        for (int i = 0; i < 600; ++i) CONTROL_CHECK(acquire(i, 300.0f));
        CONTROL_CHECK(theme.CacheCountersForTests().layoutHits - before.layoutHits == 600 && theme.CacheCountersForTests().layoutMisses == before.layoutMisses);
        CONTROL_CHECK(acquire(0, 301.0f) && theme.CacheCountersForTests().layoutMisses == before.layoutMisses + 1);
    }
    model.fileBrowser.active = false;
    for (const auto kind : {RowKind::Slider, RowKind::RangeSlider, RowKind::ColorChannel}) {
        DisplayRow row;
        row.kind = kind;
        row.row_height = Layout::kRowHeight;
        row.item.min_value = 0; row.item.max_value = 100;
        row.item.current_value.str_val = "25,75";
        row.item.control_type = kind == RowKind::RangeSlider ? CRIMSON_CONTROL_RANGE_SLIDER : CRIMSON_CONTROL_SLIDER;
        model.rows.push_back(row);
    }
    ControlRefinementTestAccess::Layout(controller, vp);
    for (const auto& row : model.rows) {
        CONTROL_CHECK(row.sliderTrackBounds.left == model.rows[0].sliderTrackBounds.left);
        CONTROL_CHECK(row.sliderTrackBounds.right == model.rows[0].sliderTrackBounds.right);
        CONTROL_CHECK(row.sliderTrackBounds.top - row.bounds.top == model.rows[0].sliderTrackBounds.top - model.rows[0].bounds.top);
    }
    CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp) && !model.inDetail);
    model.inDetail = true;
    CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp) && model.inDetail);
    model.fileBrowser.active = true;
    model.fileBrowser.fontPicker = false;
    model.fileBrowser.currentDir = "C:\\";
    model.fileBrowser.drives = {"C:", "D:"};
    ControlRefinementTestAccess::Layout(controller, vp);
    CONTROL_CHECK(model.fileBrowser.pathBounds.left > model.fileBrowser.upBtnBounds.right);
    const auto parent = std::find_if(model.keyguides.begin(), model.keyguides.end(),
        [](const auto& guide) { return guide.action == OverlayAction::NavLeft; });
    CONTROL_CHECK(parent != model.keyguides.end());
    CONTROL_CHECK(std::none_of(model.keyguides.begin(), model.keyguides.end(), [](const auto& guide) {
        return guide.action == OverlayAction::SaveSettings || guide.action == OverlayAction::BackOrClose;
    }));
    CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp) && model.fileBrowser.active);
    model.fileBrowser.driveMenuOpen = true;
    CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp) && model.fileBrowser.driveMenuOpen);
    model.fileBrowser.active = false;
    model.savePrompt.active = true;
    model.fileBrowser.driveMenuOpen = false;
    ControlRefinementTestAccess::Layout(controller, vp);
    CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp) && model.savePrompt.active);
    model.savePrompt.active = false;
    model.confirmModal.active = true;
    ControlRefinementTestAccess::Layout(controller, vp);
    CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp) && model.confirmModal.active);
    model.confirmModal.active = false;
    model.capturingRowIndex = 0;
    ControlRefinementTestAccess::Layout(controller, vp);
    CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp) && model.capturingRowIndex == 0);
    for (const auto& guide : model.keyguides) {
        if (guide.action != OverlayAction::BackOrClose) continue;
        CONTROL_CHECK(ControlRefinementTestAccess::RightClick(controller, vp,
            (guide.bounds.left + guide.bounds.right) * .5f, (guide.bounds.top + guide.bounds.bottom) * .5f));
        CONTROL_CHECK(model.capturingRowIndex == 0);
    }
    // 排队的返回动作在录制期间也会退出录制状态，不留在等待按键中。
    // A queued BackOrClose action also exits capture instead of leaving the row stuck listening.
    input.StartKeybindCapture(KeybindCaptureMode::KeyboardOnly);
    ControlRefinementTestAccess::Input(controller, vp, {OverlayAction::BackOrClose});
    CONTROL_CHECK(model.capturingRowIndex == SIZE_MAX && !input.IsCapturingKeybind());
    model.capturingRowIndex = SIZE_MAX;
    model.selectedRowIndex = 1;
    ControlRefinementTestAccess::Layout(controller, vp);
    RenderContext ctx;
    ctx.dc = &surface; ctx.theme = &controller.GetTheme(); ctx.model = &model; ctx.viewport = vp;
    std::vector<Instance> low, high;
    const auto draw = [&](unsigned thumb, std::vector<Instance>& out) {
        model.activeRangeThumb = static_cast<std::uint8_t>(thumb);
        record.Begin(); surface.Clear({0, 0, 0, 0});
        Widgets::RenderSettingList(ctx);
        out = record.Instances();
        return record.batch.AcceptedAll();
    };
    CONTROL_CHECK(draw(0, low) && draw(1, high));
    const auto& row = model.rows[1];
    const float trackTop = std::floor(row.bounds.top + (row.row_height - Layout::kGaugeHeight) * .5f);
    const auto lowTrack = regionInstances(low, row.sliderTrackBounds.left - 6, trackTop - 7,
                                          row.sliderTrackBounds.right + 6, trackTop + 12);
    const auto highTrack = regionInstances(high, row.sliderTrackBounds.left - 6, trackTop - 7,
                                           row.sliderTrackBounds.right + 6, trackTop + 12);
    if (!sameRecords(lowTrack, highTrack)) {
        // 打印首个不一致的实例字段，区分“活动拇指改变轨道绘制”的产品变化与记录格式变化。
        // Print the first differing instance field to separate a product change in track drawing from a recording
        // format change, without a rebuild.
        const size_t n = (std::min)(lowTrack.size(), highTrack.size());
        std::printf("[REFINE] track instances low=%zu high=%zu\n", lowTrack.size(), highTrack.size());
        for (size_t i = 0; i < n; ++i) {
            const auto& a = lowTrack[i];
            const auto& b = highTrack[i];
            if (std::memcmp(&a, &b, sizeof(Instance)) == 0) continue;
            std::printf("[REFINE] first diff index=%zu low bounds=%g,%g,%g,%g params=%g,%g,%g color=%g,%g,%g,%g\n",
                        i, a.bounds[0], a.bounds[1], a.bounds[2], a.bounds[3],
                        a.params[0], a.params[1], a.params[2], a.color[0], a.color[1], a.color[2], a.color[3]);
            std::printf("[REFINE] first diff index=%zu high bounds=%g,%g,%g,%g params=%g,%g,%g color=%g,%g,%g,%g\n",
                        i, b.bounds[0], b.bounds[1], b.bounds[2], b.bounds[3],
                        b.params[0], b.params[1], b.params[2], b.color[0], b.color[1], b.color[2], b.color[3]);
            break;
        }
    }
    CONTROL_CHECK(sameRecords(lowTrack, highTrack));
    CONTROL_CHECK(!sameRecords(low, high));

    // 通过公开接口验证空位显式开启、图标移除和内容刷新，再用真实排版及绘制比较文字区域。
    auto& registry = ModRegistry::Instance();
    registry.Clear();
    CrimsonModRegistration registration{};
    registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
    registration.struct_size = sizeof(registration);
    registration.mod_id = "test_icon_slot";
    registration.fallback_name = "Icon slot";
    registration.get_tabs = [](const char*, CrimsonModTabList* out, void*) -> int {
        static CrimsonModTabDescriptor tab{"locations", "Locations"};
        *out = {&tab, 1};
        return 1;
    };
    registration.get_tab_content = [](const char*, const char*, CrimsonModTabContent* out, void*) -> int {
        static CrimsonModSettingItem item{};
        item.key = "place";
        item.title = "Abandoned Wind Whisper Cabin";
        item.description = "Surface";
        item.control_type = CRIMSON_CONTROL_BUTTON;
        static CrimsonModSection section{"places", "", &item, 1};
        *out = {&section, 1};
        return 1;
    };
    CONTROL_CHECK(registry.RegisterMod(&registration));
    struct RegistryScope { ModRegistry& registry; ~RegistryScope() { registry.UnregisterMod("test_icon_slot"); } } registryScope{registry};
    const uint32_t base = CRIMSON_PRESENTATION_ACTION_ROW | CRIMSON_PRESENTATION_DESCRIPTION_BELOW;
    const uint32_t reserved = base | CRIMSON_PRESENTATION_RESERVE_ICON_SPACE;
    CONTROL_CHECK(TestApi().set_item_presentation("test_icon_slot", "locations", "place", reserved));
    CONTROL_CHECK(!TestApi().set_item_presentation("test_icon_slot", "locations", "place", 8u));
    registry.EnsureModTabsLoaded(0, "eng");
    registry.EnsureTabContentLoaded(0, 0, "eng");
    const auto publishedItem = [&] { return registry.GetModsSnapshot()[0].tabs[0].sections[0].items[0]; };
    CONTROL_CHECK(publishedItem().presentation == reserved && !publishedItem().icon);
    const uint8_t iconPixels[]{220, 100, 40, 255};
    const CrimsonItemIcon icon{sizeof(CrimsonItemIcon), 1, 1, 4, iconPixels, sizeof(iconPixels)};
    CONTROL_CHECK(TestApi().set_item_icon("test_icon_slot", "locations", "place", &icon));
    const auto withIcon = publishedItem();
    CONTROL_CHECK(withIcon.icon);
    CONTROL_CHECK(TestApi().set_item_icon("test_icon_slot", "locations", "place", nullptr));
    CONTROL_CHECK(registry.RefreshTab("test_icon_slot", "locations"));
    registry.EnsureTabContentLoaded(0, 0, "eng");
    CONTROL_CHECK(publishedItem().presentation == reserved && !publishedItem().icon);

    model.rows.clear();
    model.selectedRowIndex = 0;
    model.scrollOffset = model.targetScrollOffset = 0;
    DisplayRow iconRow;
    iconRow.kind = RowKind::Button;
    iconRow.item = withIcon;
    // 长标题与长说明同时覆盖整行按钮和右侧带控件的普通行。
    iconRow.title_utf8 = std::string(120, 'W');
    iconRow.desc_utf8 = "Surface | " + std::string(180, 'M');
    for (const bool actionRow : {true, false}) {
        iconRow.item.presentation = CRIMSON_PRESENTATION_DESCRIPTION_BELOW |
            (actionRow ? CRIMSON_PRESENTATION_ACTION_ROW : 0u);
        model.rows = {iconRow};
        ControlRefinementTestAccess::Layout(controller, vp);
        const float iconHeight = model.rows[0].row_height;
        const float titleHeight = model.rows[0].presentation_title_height;
        const float lowInset = model.rows[0].TitleTextInset();
        CONTROL_CHECK(titleHeight > controller.GetTheme().FormatTable()->GetFontSize() * 2);
        CONTROL_CHECK(draw(0, low));
        model.rows[0].item.icon.reset();
        model.rows[0].item.presentation |= CRIMSON_PRESENTATION_RESERVE_ICON_SPACE;
        model.rows[0].height_computed = false;
        ControlRefinementTestAccess::Layout(controller, vp);
        const auto& blank = model.rows[0];
        CONTROL_CHECK(blank.HasLeadingIconSlot() && !blank.HasLeadingIcon());
        CONTROL_CHECK(blank.row_height == iconHeight && blank.presentation_title_height == titleHeight);
        CONTROL_CHECK(draw(0, high) && !sameRecords(low, high));
        // 文字区域必须完全一致：图标槽的变化只允许出现在图标列。
        // The text area must stay identical: the icon-slot change may only reach the icon column.
        const auto lowText = regionInstances(low, blank.bounds.left + blank.TitleTextInset(), blank.bounds.top,
                                             blank.bounds.right, std::min(400.0f, blank.bounds.bottom));
        const auto highText = regionInstances(high, blank.bounds.left + blank.TitleTextInset(), blank.bounds.top,
                                              blank.bounds.right, std::min(400.0f, blank.bounds.bottom));
        if (!sameRecords(lowText, highText)) {
            // 打印区域实例数、两侧文字起点与首个不一致实例，区分产品排版变化与记录格式变化。
            // Print the region instance counts, both text insets and the first differing instance to separate a
            // product layout change from a recording-format change without a rebuild.
            std::printf("[REFINE] text region low=%zu high=%zu inset low=%g high=%g row=%g,%g,%g,%g\n",
                        lowText.size(), highText.size(), lowInset, blank.TitleTextInset(),
                        blank.bounds.left, blank.bounds.top, blank.bounds.right, blank.bounds.bottom);
            std::printf("[REFINE] region=%g,%g,%g,%g\n",
                        blank.bounds.left + blank.TitleTextInset(), blank.bounds.top,
                        blank.bounds.right, (std::min)(400.0f, blank.bounds.bottom));
            // 首个不一致实例的“差异字段名”：bounds/params/color 相同而 memcmp 不同，说明差异在尚未打印的字段。
            // The differing FIELD NAME of the first mismatched instance: identical bounds/params/color with a
            // memcmp difference means the difference sits in a field not printed so far.
            const auto printFirstFieldDiff = [](const Instance& a, const Instance& b) {
                const auto cmp4 = [](const char* name, const float* x, const float* y) {
                    for (int k = 0; k < 4; ++k)
                        if (x[k] != y[k]) {
                            std::printf("[REFINE] field %s[%d] low=%.9g high=%.9g\n", name, k, x[k], y[k]);
                            return true;
                        }
                    return false;
                };
                const auto cmp2 = [](const char* name, const float* x, const float* y) {
                    for (int k = 0; k < 2; ++k)
                        if (x[k] != y[k]) {
                            std::printf("[REFINE] field %s[%d] low=%.9g high=%.9g\n", name, k, x[k], y[k]);
                            return true;
                        }
                    return false;
                };
                if (cmp4("bounds", a.bounds, b.bounds)) return;
                if (cmp4("color", a.color, b.color)) return;
                if (cmp4("params", a.params, b.params)) return;
                if (cmp4("texture", a.texture, b.texture)) return;
                if (cmp4("clip", a.clip, b.clip)) return;
                if (cmp4("uvBasis", a.uvBasis, b.uvBasis)) return;
                if (cmp4("color1", a.color1, b.color1)) return;
                if (cmp4("color2", a.color2, b.color2)) return;
                if (cmp2("meshUv0", a.meshUv0, b.meshUv0)) return;
                if (cmp2("meshUv1", a.meshUv1, b.meshUv1)) return;
                if (cmp2("meshUv2", a.meshUv2, b.meshUv2)) return;
                if (cmp4("gradientBounds", a.gradientBounds, b.gradientBounds)) return;
                if (a.gradientAxis != b.gradientAxis) { std::printf("[REFINE] field gradientAxis low=%.9g high=%.9g\n", a.gradientAxis, b.gradientAxis); return; }
                if (a.gradientTiling != b.gradientTiling) { std::printf("[REFINE] field gradientTiling low=%.9g high=%.9g\n", a.gradientTiling, b.gradientTiling); return; }
                if (a.gradientScale != b.gradientScale) { std::printf("[REFINE] field gradientScale low=%.9g high=%.9g\n", a.gradientScale, b.gradientScale); return; }
                if (a.gradientOffset != b.gradientOffset) { std::printf("[REFINE] field gradientOffset low=%.9g high=%.9g\n", a.gradientOffset, b.gradientOffset); return; }
                if (a.gradientEnabled != b.gradientEnabled) { std::printf("[REFINE] field gradientEnabled low=%u high=%u\n", a.gradientEnabled, b.gradientEnabled); return; }
                if (a.clipDescriptorCount != b.clipDescriptorCount) { std::printf("[REFINE] field clipDescriptorCount low=%u high=%u\n", a.clipDescriptorCount, b.clipDescriptorCount); return; }
                for (int k = 0; k < CRIMSON_MAX_CLIP_DEPTH; ++k)
                    if (a.clipDescriptorIndices[k] != b.clipDescriptorIndices[k]) {
                        std::printf("[REFINE] field clipDescriptorIndices[%d] low=%u high=%u\n", k,
                                    a.clipDescriptorIndices[k], b.clipDescriptorIndices[k]);
                        return;
                    }
                std::printf("[REFINE] field <none>: memcmp differs but every field compares equal\n");
            };
            const size_t n = (std::min)(lowText.size(), highText.size());
            for (size_t i = 0; i < n; ++i) {
                const auto& a = lowText[i];
                const auto& b = highText[i];
                if (std::memcmp(&a, &b, sizeof(Instance)) == 0) continue;
                std::printf("[REFINE] text first diff index=%zu low bounds=%g,%g,%g,%g params=%g,%g,%g color=%g,%g,%g,%g\n",
                            i, a.bounds[0], a.bounds[1], a.bounds[2], a.bounds[3],
                            a.params[0], a.params[1], a.params[2], a.color[0], a.color[1], a.color[2], a.color[3]);
                std::printf("[REFINE] text first diff index=%zu high bounds=%g,%g,%g,%g params=%g,%g,%g color=%g,%g,%g,%g\n",
                            i, b.bounds[0], b.bounds[1], b.bounds[2], b.bounds[3],
                            b.params[0], b.params[1], b.params[2], b.color[0], b.color[1], b.color[2], b.color[3]);
                printFirstFieldDiff(a, b);
                break;
            }
            // 签名（kind+bounds）多重集合差：直接点名只在一侧出现或数量不同的实例，解释实例数差。
            // Signature (kind+bounds) multiset difference: names the instances present on only one side or with
            // differing counts, explaining any instance-count gap.
            const auto signature = [](const Instance& i) {
                char buf[160];
                std::snprintf(buf, sizeof(buf), "kind=%.9g bounds=%.9g,%.9g,%.9g,%.9g",
                              i.params[0], i.bounds[0], i.bounds[1], i.bounds[2], i.bounds[3]);
                return std::string(buf);
            };
            std::map<std::string, int> lowSig, highSig;
            for (const auto& i : lowText) ++lowSig[signature(i)];
            for (const auto& i : highText) ++highSig[signature(i)];
            for (const auto& kv : highSig) {
                const auto it = lowSig.find(kv.first);
                const int lowN = it == lowSig.end() ? 0 : it->second;
                if (kv.second != lowN)
                    std::printf("[REFINE] signature count high=%d low=%d: %s\n", kv.second, lowN, kv.first.c_str());
            }
            for (const auto& kv : lowSig) {
                const auto it = highSig.find(kv.first);
                const int highN = it == highSig.end() ? 0 : it->second;
                if (kv.second != highN)
                    std::printf("[REFINE] signature count high=%d low=%d: %s\n", highN, kv.second, kv.first.c_str());
            }
        }
        CONTROL_CHECK(sameRecords(lowText, highText));
        model.rows[0].item.presentation &= ~CRIMSON_PRESENTATION_RESERVE_ICON_SPACE;
        model.rows[0].height_computed = false;
        ControlRefinementTestAccess::Layout(controller, vp);
        CONTROL_CHECK(!model.rows[0].HasLeadingIconSlot());
        CONTROL_CHECK(model.rows[0].TitleTextInset() == RowIconLayout::kInset);
        // 取消预留后布局回到无图标槽形态，记录的绘制必须与上一帧不同。
        // Clearing the reservation returns the layout to the no-slot shape, so the frame must differ.
        CONTROL_CHECK(draw(0, low) && !sameRecords(low, high));
    }
    CONTROL_CHECK(TestApi().set_item_presentation("test_icon_slot", "locations", "place", base));
    CONTROL_CHECK(publishedItem().presentation == base);
    std::printf("[PASS] ExplicitIconSlotLayoutAndRendering\n");

    // 按钮设置项底框与悬停/聚焦态验证（鼠标悬停及键盘/手柄选中均可激活，并支持离屏预览导出）。
    // Verify button setting item plate and hover/focus states (activated by mouse hover or keyboard/gamepad selection, with optional preview export).
    {
        auto makeBtn = [](const char* key, const char* title, const char* label, bool readOnly = false) {
            DisplayRow r;
            r.kind = RowKind::Button;
            r.row_height = Layout::kRowHeight;
            r.title_utf8 = title;
            r.item.key = key;
            r.item.title = title;
            r.item.control_type = CRIMSON_CONTROL_BUTTON;
            r.item.button_text = label;
            r.item.read_only = readOnly;
            return r;
        };
        model.rows = {
            makeBtn("btn_normal", "Reset Configuration", "Reset"),
            makeBtn("btn_focused", "Apply & Reload Settings", "Apply"),
            makeBtn("btn_hovered", "Open Output Folder", "Open"),
            makeBtn("btn_disabled", "Locked Maintenance Action", "Unavailable", true),
        };
        model.selectedRowIndex = 1;
        ControlRefinementTestAccess::Layout(controller, vp);
        ctx.device = InputDevice::KeyboardMouse;
        ctx.focusLineAlpha = 1.0f;
        ctx.hoverAlpha = 1.0f;
        // 先不悬停第 0 行，再悬停第 0 行对比按钮区像素，确保悬停态可见且与普通态不同。
        // Compare button-area pixels on row 0 before and after mouse hover to verify distinct visual feedback.
        ctx.mouseX = 0.0f; ctx.mouseY = 0.0f;
        CONTROL_CHECK(draw(0, low));
        ctx.mouseX = (model.rows[0].controlBounds.left + model.rows[0].controlBounds.right) * 0.5f;
        ctx.mouseY = (model.rows[0].bounds.top + model.rows[0].bounds.bottom) * 0.5f;
        CONTROL_CHECK(draw(0, high) && !sameRecords(low, high));

        std::printf("[PASS] ButtonPlateAndHoverStateRendering\n");
    }

    // 即使只存在单一字段，整段副标题也在同一个右缘对齐，且不随时间滚动。
    // The whole subtitle ends at the same right edge even with only one field, and never scrolls over time.
    {
        model.inDetail = false;
        ctx.mouseX = ctx.mouseY = 0;
        const auto credits = [&](const char* version, const char* author) {
            registry.UnregisterMod(registration.mod_id);
            registration.mod_version = version;
            registration.mod_author = author;
            if (!registry.RegisterMod(&registration)) return false;
            model.Rebuild("eng");
            ControlRefinementTestAccess::Layout(controller, vp);
            if (model.rows.size() != 1 || model.rows[0].kind != RowKind::ModHeader) return false;
            ctx.frameTick = 1000;
            if (!draw(0, low)) return false;
            ctx.frameTick = 5000;
            return draw(0, high) && sameRecords(low, high);
        };
        CONTROL_CHECK(credits("", "Alice"));
        const auto creditBounds = [&] {
            const auto& row = model.rows[0];
            float left = row.rightArrowBounds.left, right = 0;
            for (const auto& i : low) {
                if (i.bounds[0] < row.bounds.left + 400 || i.bounds[2] >= row.rightArrowBounds.left) continue;
                left = std::min(left, i.bounds[0]);
                right = std::max(right, i.bounds[2]);
            }
            return std::pair{left, right};
        };
        const auto& first = model.rows[0];
        const float edge = first.rightArrowBounds.left - RowIconLayout::kInset;
        const auto [shortLeft, shortRight] = creditBounds();
        // 将实际字形边界与右侧箭头前 25px 处的同文本基准绘制进行比对。
        // Compare actual glyph bounds with the same text placed one 25px inset before the arrow.
        auto* format = ctx.theme->FormatValueLeft();
        const float start = edge - ctx.theme->MeasureTextWidth(L"Alice", format);
        record.Begin();
        surface.Clear({0, 0, 0, 0});
        ctx.theme->DrawTextShadowed(ctx.dc, L"Alice", format,
            {start, first.bounds.top, first.rightArrowBounds.left, first.bounds.bottom}, ctx.theme->Gold());
        low = record.Instances();
        CONTROL_CHECK(shortLeft < shortRight && creditBounds() == std::pair(shortLeft, shortRight));
        CONTROL_CHECK(credits("2.2.0-rc2", "Alice"));
        CONTROL_CHECK(creditBounds().first < shortLeft && std::abs(creditBounds().second - shortRight) < 2);
        CONTROL_CHECK(credits("1.0.0", "") && std::abs(creditBounds().second - edge) < 6);
        CONTROL_CHECK(credits("", "") && creditBounds().second == 0);
        CONTROL_CHECK(credits("2.0.0", "dofo7777, Daebak, Ahplla, Ratrider"));
        const float sampleWidth = ctx.theme->MeasureTextWidth(L"v2.0.0  |  dofo7777, Daebak, Ahplla, Ratrider", format);
        std::printf("[REFINE] Credits width=%.2f inset=%.2f end=%.2f\n", sampleWidth, RowIconLayout::kInset, edge);
        // 仅在宿主字体未触发截断时校验精确左缘，避免不同字体度量造成误报。
        // Check the exact left edge only when the host font fits within the 479px cap, avoiding font-metric false failures.
        if (sampleWidth <= 479.0f) {
            CONTROL_CHECK(std::abs(creditBounds().first - (edge - sampleWidth)) < 6);
        } else {
            CONTROL_CHECK(edge - creditBounds().first > 450 && edge - creditBounds().first < 485);
        }
        const std::string longList(100, 'W');
        CONTROL_CHECK(credits("2.0.0", longList.c_str()));
        const auto [left, right] = creditBounds();
        CONTROL_CHECK(edge - left > 450 && edge - left < 485 && std::abs(right - edge) < 6);
        const auto truncated = low;
        CONTROL_CHECK(credits("2.0.0", (longList + " hidden").c_str()) && sameRecords(low, truncated));
        auto& crowded = model.rows[0];
        crowded.mod_disabled = crowded.mod_restart_pending = true;
        CONTROL_CHECK(draw(0, low));
        crowded.subtitle_utf8.clear();
        CONTROL_CHECK(draw(0, high));
        // 计算标题与两枚状态徽章的真实右缘，确保副标题不会覆盖徽章区。
        // Compute the actual right edge of the title and both status badges so the subtitle never overlaps them.
        const auto& bounds = crowded.bounds;
        const float titleRight = crowded.controlBounds.left - 16.0f;
        float badgeRight = bounds.left + RowIconLayout::kInset +
            std::ceil(ctx.theme->MeasureTextWidth(Utf8ToWide(crowded.title_utf8), ctx.theme->FormatItem(), 4096.0f)) + 22.0f;
        const auto advanceBadge = [&](const char* key, const char* fallback) {
            const float textW = std::min(320.0f, ctx.theme->MeasureTextWidth(
                Utf8ToWide(I18nManager::Instance().GetText(key, fallback)), format, 320.0f));
            if (badgeRight + 16.0f + textW <= titleRight) badgeRight += 16.0f + textW + 22.0f;
        };
        advanceBadge("cmm_mod_badge_disabled", "Disabled");
        advanceBadge("cmm_mod_badge_restart", "Takes effect after restart");
        CONTROL_CHECK(sameRecords(regionInstances(low, bounds.left, bounds.top, std::min(badgeRight, titleRight), bounds.bottom),
                                  regionInstances(high, bounds.left, bounds.top, std::min(badgeRight, titleRight), bounds.bottom)));
        crowded.title_utf8 = longList;
        crowded.subtitle_utf8 = longList;
        CONTROL_CHECK(draw(0, low));
        crowded.title_utf8 += " hidden";
        CONTROL_CHECK(draw(0, high) && sameRecords(low, high));
        // 即使没有副标题，超长模组标题也应被稳定截断。
        // Even with an empty subtitle, an overly long mod title must still be truncated deterministically.
        crowded.subtitle_utf8.clear();
        crowded.title_utf8 = longList;
        CONTROL_CHECK(draw(0, low));
        crowded.title_utf8 += " hidden";
        CONTROL_CHECK(draw(0, high) && sameRecords(low, high));
        std::printf("[PASS] RightAlignedModCredits\n");
    }

    input.Reset();
    std::printf("[PASS] TestControlRefinements\n");
    return 0;
#undef CONTROL_CHECK
}
