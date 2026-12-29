// 示例演示模组 DLL：演示 6 个页签、500+ 填充设置项、全部控件类型与动态标题刷新的测试模组
// Sample demo mod DLL: demo mod exercising 6 tabs, 500+ filler settings, all control types and dynamic title updates
#include "crimson_mod_menu.hpp"


#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {
// 一次连接复用函数表，模组对象绑定 ID。
// Connect once and reuse the table through a mod object with a bound ID.
crimson::Client g_client;
crimson::Mod g_mod(g_client, "sample_demo_mod");

// 独立弹窗使用 v1 的句柄与单次结果回调，不复用按钮确认属性。
// Standalone dialogs use v1 handles and one-shot result callbacks independently of button confirmation properties.
struct DialogDemoState {
    CrimsonDialogHandle handle = 0;
    CrimsonDialogResult result = CRIMSON_DIALOG_CANCELLED;
    int callback_count = 0;
    bool chinese = false;
};
DialogDemoState g_dialog_demo;

// 输入结果在回调内复制到模组状态；示例只保留本次会话，卸载前注销会移除待处理回调。
// Copy input results into mod state during the callback; this demo keeps session state and unregister removes pending callbacks before unload.
struct InputDemoState { CrimsonDialogHandle handle = 0; std::string single, multiline; } g_input_demo;
void ShowInputDemo(bool multiline) {
    if (g_input_demo.handle) return;
    const bool zh = g_dialog_demo.chinese;
    CrimsonInputDialogOptions options{};
    options.struct_size = sizeof(options);
    options.title = multiline ? (zh ? "多行输入" : "Multiline Input") : (zh ? "单行输入" : "Single Line Input");
    auto& value = multiline ? g_input_demo.multiline : g_input_demo.single;
    options.initial_text = value.c_str();
    options.max_bytes = multiline ? 4096 : 128;
    options.user_data = &value;
    options.on_result = [](CrimsonDialogHandle, CrimsonDialogResult result, const char* text, void* user) {
        g_input_demo.handle = 0;
        if (result == CRIMSON_DIALOG_YES && text) *static_cast<std::string*>(user) = text;
        g_mod.Refresh("tab_general");
    };
    g_input_demo.handle = multiline ? g_mod.ShowMultilineInputDialog(options) : g_mod.ShowInputDialog(options);
    if (!g_input_demo.handle) {
        CrimsonDialogOptions error{};
        error.message = zh ? "输入弹窗暂不可用，请更新菜单或等待其他弹窗关闭。" : "Input dialog unavailable. Update the menu or wait for queued dialogs to close.";
        g_mod.ShowDialog(error);
    }
}

CrimsonModSettingItem DialogResultItem(bool chinese) {
    const char* message = chinese ? "尚未选择" : "No selection yet";
    if (g_dialog_demo.callback_count) {
        if (g_dialog_demo.result == CRIMSON_DIALOG_YES) message = chinese ? "已确认" : "Confirmed";
        else if (g_dialog_demo.result == CRIMSON_DIALOG_NO) message = chinese ? "已取消" : "Declined";
        else message = chinese ? "弹窗已关闭" : "Dialog closed";
    }
    return crimson::Item(CRIMSON_CONTROL_STATUS_BADGE, "General.DialogResult",
        chinese ? "最近弹窗结果" : "Last Dialog Result", crimson::Value(message));
}

void SampleDialogResult(CrimsonDialogHandle handle, CrimsonDialogResult result, void*) {
    if (g_dialog_demo.handle != handle) return;
    g_dialog_demo.handle = 0;
    g_dialog_demo.result = result;
    ++g_dialog_demo.callback_count;
    g_mod.UpdateItem("tab_general", DialogResultItem(g_dialog_demo.chinese));
}

// 知识弹窗示例：程序化生成 320×320 的 RGBA8 图片，验证弹窗大图插槽与关闭回调。
// Knowledge popup demo: a generated 320x320 RGBA8 image exercising the popup image slot and its dismissal callback.
struct KnowledgeDemoState {
    CrimsonDialogHandle handle = 0;
    std::vector<std::uint8_t> image;
    CrimsonKnowledgePopupImage image_descriptor{};
    CrimsonDialogResult result = CRIMSON_DIALOG_CANCELLED;
    int closed_count = 0;
    bool chinese = false;
};

KnowledgeDemoState g_knowledge_demo;

// 生成示例图片：暗底、暖色光晕与斜纹，仅用于演示图片插槽。
// Generate the demo image: dark base, warm halo and diagonal stripes that only exercise the image slot.
void BuildKnowledgeDemoImage() {
    constexpr std::uint32_t size = 320;
    g_knowledge_demo.image.assign(static_cast<std::size_t>(size) * size * 4u, 0);
    const float center = (size - 1) * 0.5f;
    for (std::uint32_t y = 0; y < size; ++y) {
        for (std::uint32_t x = 0; x < size; ++x) {
            const float dx = (x - center) / center;
            const float dy = (y - center) / center;
            const float distance = std::sqrt(dx * dx + dy * dy);
            const float halo = std::max(0.0f, 1.0f - distance);
            const float glow = halo * halo * 0.85f;
            const float stripes = ((x + y) % 48u) < 4u ? 0.10f : 0.0f;
            const float base[3] = {0.09f + 0.22f * y / size, 0.10f + 0.18f * y / size, 0.11f + 0.15f * y / size};
            const float warm[3] = {0.98f, 0.72f, 0.45f};
            auto* pixel = g_knowledge_demo.image.data() + (static_cast<std::size_t>(y) * size + x) * 4u;
            for (int c = 0; c < 3; ++c) {
                const float value = std::clamp(base[c] * (1.0f - glow) + warm[c] * glow + stripes, 0.0f, 1.0f);
                pixel[c] = static_cast<std::uint8_t>(std::lround(value * 255.0f));
            }
            // 边缘 1px 外框，便于在审计图上确认图片实际边界。
            // A 1px frame marks the real image bounds on audit renders.
            if (!x || !y || x + 1 == size || y + 1 == size) {
                pixel[0] = 0xf0; pixel[1] = 0xd8; pixel[2] = 0xb0;
            }
            pixel[3] = 255u;
        }
    }
    g_knowledge_demo.image_descriptor = {};
    g_knowledge_demo.image_descriptor.struct_size = sizeof(CrimsonKnowledgePopupImage);
    g_knowledge_demo.image_descriptor.width = size;
    g_knowledge_demo.image_descriptor.height = size;
    g_knowledge_demo.image_descriptor.stride_bytes = size * 4u;
    g_knowledge_demo.image_descriptor.pixels_rgba8 = g_knowledge_demo.image.data();
    g_knowledge_demo.image_descriptor.byte_count = g_knowledge_demo.image.size();
}

CrimsonModSettingItem KnowledgeResultItem(bool chinese) {
    const char* message = chinese ? "尚未关闭" : "Not dismissed yet";
    if (g_knowledge_demo.closed_count)
        message = g_knowledge_demo.result == CRIMSON_DIALOG_NO ? (chinese ? "已关闭" : "Dismissed")
                                                             : (chinese ? "已取消" : "Cancelled");
    return crimson::Item(CRIMSON_CONTROL_STATUS_BADGE, "General.KnowledgeResult",
        chinese ? "知识弹窗状态" : "Knowledge Popup Status", crimson::Value(message));
}

void SampleKnowledgePopupResult(CrimsonDialogHandle handle, CrimsonDialogResult result, void*) {
    if (g_knowledge_demo.handle != handle) return;
    g_knowledge_demo.handle = 0;
    g_knowledge_demo.result = result;
    ++g_knowledge_demo.closed_count;
    g_mod.UpdateItem("tab_general", KnowledgeResultItem(g_knowledge_demo.chinese));
}

void ShowKnowledgePopupDemo(bool withImage) {
    if (g_knowledge_demo.handle) return;
    const bool zh = g_knowledge_demo.chinese;
    if (withImage && g_knowledge_demo.image.empty()) BuildKnowledgeDemoImage();
    CrimsonKnowledgePopup popup{};
    popup.struct_size = sizeof(CrimsonKnowledgePopup);
    popup.category = zh ? "示例模组 · 知识" : "Sample Mod - Knowledge";
    popup.title = withImage ? (zh ? "水墨羊皮卷的来历" : "Origin of the Ink Scroll")
                            : (zh ? "没有配图的知识条目" : "Knowledge Entry Without Image");
    popup.message = withImage
        ? (zh ? "这条知识由示例模组提供，用于验证知识弹窗的大图插槽：图片按原始比例放在 330 像素方框内，上下各留 10 像素渐隐。关闭后结果会写回设置列表。"
              : "This entry comes from the sample mod to verify the popup image slot: the image keeps its own aspect inside the 330 pixel box with a 10 pixel fade at the top and bottom. The dismissal result is written back to the settings list.")
        : (zh ? "省略图片时弹窗只显示分类、标题与正文，布局高度按文字自动收缩。"
              : "Without an image the popup shows only the category, title and body, and its height follows the text.");
    popup.close_text = zh ? "关闭" : "Close";
    popup.image = withImage ? &g_knowledge_demo.image_descriptor : nullptr;
    popup.on_result = &SampleKnowledgePopupResult;
    g_knowledge_demo.handle = g_mod.ShowKnowledgePopup(popup);
}

void ShowSampleDialog(bool hold) {
    if (g_dialog_demo.handle) return;
    const bool zh = g_dialog_demo.chinese;
    CrimsonDialogOptions options{};
    options.title = zh ? "示例模组弹窗" : "Sample Mod Dialog";
    options.message = hold
        ? (zh ? "长按确认 1 秒，或取消返回。选择结果会显示在设置列表中。" : "Hold Confirm for one second, or cancel. Your choice appears in the settings list.")
        : (zh ? "确认或取消后，选择结果会显示在设置列表中。" : "Confirm or cancel. Your choice appears in the settings list.");
    options.yes_text = zh ? "确认" : "Confirm";
    options.no_text = zh ? "取消" : "Cancel";
    options.yes_hold_ms = hold ? 1000 : 0;
    options.on_result = &SampleDialogResult;
    g_dialog_demo.handle = g_mod.ShowDialog(options);
}

void SetDemoOverlayEnabled(bool enabled) {
    CrimsonOverlayLayer update{};
    update.fields = CRIMSON_OVERLAY_ENABLED;
    update.enabled = enabled;
    g_mod.SetOverlay("sample_demo_overlay", &update);
}

// 滤镜演示叠加层的图层 id 与开关状态（菜单里的 Toggle 绑定它，渲染回调读它）。
// Layer id and enable switch of the filter demo overlay (bound to the menu Toggle, read by the render callback).
constexpr const char* kFilterDemoLayer = "sample_filter_demo";
// 默认启用，与合并前 starter_mod 的 g_filter_demo{true} 行为一致；玩家曾在菜单里改动过该值时，
// 宿主托管持久化的存档值仍会覆盖这里的默认值。
// Enabled by default, matching the pre-merge starter_mod g_filter_demo{true} behavior; a value the
// player previously changed in the menu still overrides this default via host-managed persistence.
bool g_filter_demo_enabled = true;

void SetFilterDemoOverlayEnabled(bool enabled) {
    CrimsonOverlayLayer update{};
    update.fields = CRIMSON_OVERLAY_ENABLED;
    update.enabled = enabled;
    g_mod.SetOverlay(kFilterDemoLayer, &update);
}


// 模组示例状态（模拟各设置项的当前值）
// Sample mod state (simulated current values of the settings)
bool g_demo_enabled = false;
float g_demo_opacity = 0.85f;
int g_demo_style = 1;
struct DemoFontState {
    std::string name = "Auto";
    std::wstring family;
};
std::mutex g_demo_font_mutex;
DemoFontState g_demo_font;
std::string g_saved_demo_font;

// 仅在设置变化时转换 UTF-8 字体名；快照使渲染与配置回调安全共享字体状态。
// Convert UTF-8 font names only when settings change; snapshots safely share font state between rendering and config callbacks.
void SetDemoFont(const char* name) {
    DemoFontState next;
    if (name && *name) next.name = name;
    if (next.name != "Auto" && next.name != "Game") {
        const int length = static_cast<int>(next.name.size());
        const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, next.name.data(), length, nullptr, 0);
        if (count > 0) {
            next.family.resize(count);
            MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, next.name.data(), length, next.family.data(), count);
        }
    }
    std::lock_guard<std::mutex> lock(g_demo_font_mutex);
    g_demo_font = std::move(next);
}

DemoFontState GetDemoFont() {
    std::lock_guard<std::mutex> lock(g_demo_font_mutex);
    return g_demo_font;
}

int g_preset_mode = 0;
int g_scale_num = 100;
std::string g_label = "Crimson";
std::string g_notes = "Line 1\nLine 2";
std::string g_date = "2026-11-21";
std::string g_time = "11:30:00";
// 手柄 LT + RT 组合键示例，使用可读的逗号分隔名称。
// Gamepad LT + RT combo example using readable comma-separated names.
std::string g_hotkey = "LeftTrigger,RightTrigger";
std::string g_demo_hotkey = "F2"; // 默认 F2（虚拟键码 113 = VK_F2）
// default F2 (virtual-key code 113 = VK_F2)
std::string g_toast_hotkey = "F9"; // 默认 F9，用于依次演示三种 Toast 外观
// default F9, cycles the three Toast appearances
int g_multi_flags = 5; // 二进制 0101：默认选中第 1、3 项
// binary 0101: items 1 & 3 selected by default
std::string g_spawn_range = "15,65";
std::string g_open_file_path;
std::string g_export_folder_path;
std::string g_save_preset_path;

// 各类回调计数器与演示颜色，供导出函数读取
// Callback counters and demo color, exposed via the exported functions
int g_reset_clicked_count = 0;
int g_save_called_count = 0;
int g_button_handler_count = 0;
int g_activated_handler_count = 0;
int g_dynamic_click_count = 0;
int g_transform_click_count = 0;
CrimsonColorRGBA g_demo_color = { 255, 210, 146, 255 };

// 新生命周期回调计数器（全量保存快照、自绘行、第三层自绘页面与叠加层）
// New lifecycle callback counters (bulk config save, custom row, 3rd page & overlay)
int g_custom_row_enter_count = 0;
int g_custom_row_exit_count = 0;
int g_custom_row_render_count = 0;
int g_custom_row_input_count = 0;
int g_custom_page_enter_count = 0;
int g_custom_page_exit_count = 0;
int g_custom_page_render_count = 0;
int g_custom_page_input_count = 0;
int g_overlay_render_count = 0;
int g_saved_entries_count = 0;

// 自绘页面与波形交互状态
// Custom page and waveform interactive state
int g_custom_page_mode = 0;
float g_custom_page_freq = 440.0f;
float g_custom_page_amplitude = 0.75f;
int g_custom_page_focused_btn = 0;
float g_custom_page_mouse_x = -1.0f;
float g_custom_page_mouse_y = -1.0f;

// 自绘页面 7 枚交互按钮的矩形布局结构体
// Geometry layout struct for the 7 interactive buttons on the custom page
// [GameCSS] settingsview.css:59 使用页面内容坐标，控件共用绘制与命中边界。
// [GameCSS] settingsview.css:59 use content coordinates and share bounds for drawing and hit testing.
struct SampleBounds { float left, top, right, bottom; };

struct CustomPageButtonLayout {
    SampleBounds rects[7];
};

// 缓存最近一次渲染的自绘页面按钮几何布局，保证输入命中测试与渲染完全对齐
// Cache button geometry from latest render to ensure input hit testing matches rendering exactly
CustomPageButtonLayout g_custom_page_btn_layout{};

// 辅助计算自绘页面 7 枚按钮的几何布局
// Helper to compute geometry layout for 7 buttons on the custom page
CustomPageButtonLayout ComputeCustomPageButtons(float panelLeft, float panelTop, float panelWidth) {
    CustomPageButtonLayout layout{};
    const float btnW = (panelWidth - 60.0f) * 0.5f;
    const float btnH = 38.0f;
    const float startY = panelTop + 145.0f;
    // 0: 正弦波 / Sine, 1: 方波 / Square
    // 0: Sine, 1: Square
    layout.rects[0] = SampleBounds{panelLeft + 20.0f, startY, panelLeft + 20.0f + btnW, startY + btnH};
    layout.rects[1] = SampleBounds{panelLeft + 40.0f + btnW, startY, panelLeft + 40.0f + 2.0f * btnW, startY + btnH};
    // 2: 三角波 / Triangle, 3: 频谱 / Spectrum
    // 2: Triangle, 3: Spectrum
    layout.rects[2] = SampleBounds{panelLeft + 20.0f, startY + 48.0f, panelLeft + 20.0f + btnW, startY + 48.0f + btnH};
    layout.rects[3] = SampleBounds{panelLeft + 40.0f + btnW, startY + 48.0f, panelLeft + 40.0f + 2.0f * btnW, startY + 48.0f + btnH};
    // 4: 降低频率 / Freq -, 5: 增加频率 / Freq +
    // 4: Freq -, 5: Freq +
    layout.rects[4] = SampleBounds{panelLeft + 20.0f, startY + 104.0f, panelLeft + 20.0f + btnW, startY + 104.0f + btnH};
    layout.rects[5] = SampleBounds{panelLeft + 40.0f + btnW, startY + 104.0f, panelLeft + 40.0f + 2.0f * btnW, startY + 104.0f + btnH};
    // 6: 返回设置页 / Return
    // 6: Return
    layout.rects[6] = SampleBounds{panelLeft + 20.0f, startY + 160.0f, panelLeft + 40.0f + 2.0f * btnW, startY + 160.0f + btnH};
    return layout;
}

// 填充虚假设置的状态缓存（按 key 保存，切换页签或语言时保持状态）
// State cache for filler settings (keyed by setting key, persists across tab/language switches)
struct FillerState {
    bool b = false;
    int i = 0;
    float f = 0.5f;
    std::string s;
    CrimsonColorRGBA c{ 249, 213, 152, 255 };
};
std::unordered_map<std::string, FillerState> g_filler_states;

// 判断语言码是否为简体中文
// Check whether the language code means Simplified Chinese
bool IsZhCn(const char* lang) {
    // 兼容 zho-cn 与 zh-cn 两种写法
    // Accept both "zho-cn" and "zh-cn"
    return lang && (std::strcmp(lang, "zho-cn") == 0 || std::strcmp(lang, "zh-cn") == 0);
}

// 导出回调：按语言返回模组名称与描述
// Exported callback: returns the localized mod name and description
int SampleGetModInfo(const char* lang_code, CrimsonModInfo* out_info, void*) {
    if (!out_info) return 0;
    if (IsZhCn(lang_code)) {
        out_info->mod_name = "示例演示模组";
        out_info->mod_description = "演示按需懒加载、6页签 500+ 设置项、全控件类型与动态选项标题的模组示例。";
    } else {
        out_info->mod_name = "Sample Demo Mod";
        out_info->mod_description = "Demonstrates lazy-loaded 6 tabs, 500+ settings, all control types, and dynamic titles.";
    }
    return 1;
}

// 导出回调：按语言返回主页标题与摘要
// Exported callback: returns the localized homepage title and summary
int SampleGetHomepage(const char* lang_code, CrimsonModHomepage* out_hp, void*) {
    if (!out_hp) return 0;
    // 示例使用保留示例域名；实际模组应填写自己的完整主页网址。
    // The sample uses the reserved example domain; real mods should provide their full homepage URL.
    out_hp->url = "https://example.com/";
    if (IsZhCn(lang_code)) {
        out_hp->title = "主页";
        out_hp->summary = "欢迎使用示例演示模组 v1.0.0。\n\n本模组包含 6 个页签与 500+ 填充设置项，覆盖全部原生控件类型与动态标题更新。";
    } else {
        out_hp->title = "Home";
        out_hp->summary = "Welcome to Sample Demo Mod v1.0.0.\n\nIncludes 6 tabs and 500+ filler settings covering all control types and dynamic titles.";
    }
    return 1;
}

// 导出回调：返回 6 个页签描述符（标题按语言本地化）
// Exported callback: returns 6 tab descriptors (titles localized by language)
int SampleGetTabs(const char* lang_code, CrimsonModTabList* out_tabs, void*) {
    if (!out_tabs) return 0;
    // thread_local 静态缓冲：返回给宿主的指针在该线程内保持有效
    // thread_local static buffer: the pointer handed to the host stays valid on this thread
    static thread_local CrimsonModTabDescriptor s_tabs[6];
    if (IsZhCn(lang_code)) {
        s_tabs[0] = { "tab_general",    "常规" };
        s_tabs[1] = { "tab_visuals",    "视觉效果" };
        s_tabs[2] = { "tab_gameplay",   "玩法与战斗" };
        s_tabs[3] = { "tab_misc",       "杂项与工具" };
        s_tabs[4] = { "tab_audio_perf", "音频与性能" };
        s_tabs[5] = { "tab_about",      "关于与许可证" };
    } else {
        s_tabs[0] = { "tab_general",    "General" };
        s_tabs[1] = { "tab_visuals",    "Visuals" };
        s_tabs[2] = { "tab_gameplay",   "Gameplay" };
        s_tabs[3] = { "tab_misc",       "Misc & Tools" };
        s_tabs[4] = { "tab_audio_perf", "Audio & Perf" };
        s_tabs[5] = { "tab_about",      "About" };
    }
    out_tabs->tabs = s_tabs;
    out_tabs->tab_count = 6;
    return 1;
}

// 辅助函数：生成大批量填充设置项，覆盖全部 13 种控件类型
// Helper: generate bulk filler settings covering all 13 control types
void AppendFillerItems(
    std::vector<CrimsonModSettingItem>& items,
    std::deque<std::string>& pool,
    const char* prefix,
    const char* label_zh,
    const char* label_en,
    int count,
    bool zh
) {
    static const char* kOptsZh[] = { "低", "中", "高", "极高" };
    static const char* kOptsEn[] = { "Low", "Medium", "High", "Ultra" };
    // 字符串驻留：存入 pool，保证返回的 const char* 在本次调用内有效
    // String interning: store into the pool so the returned const char* stays valid for this call
    auto intern = [&](std::string s) -> const char* {
        pool.push_back(std::move(s));
        return pool.back().c_str();
    };

    // 逐个生成填充项，key 依次为 <prefix>.Item_1 .. <prefix>.Item_<count>
    // Generate filler items one by one; keys run <prefix>.Item_1 .. <prefix>.Item_<count>
    for (int idx = 1; idx <= count; ++idx) {
        const std::string key = std::string(prefix) + ".Item_" + std::to_string(idx);
        const char* kPtr = intern(key);
        const std::string titleStr = std::string(zh ? label_zh : label_en) + " #" + std::to_string(idx);
        const char* tPtr = intern(titleStr);
        const std::string descStr = std::string(zh ? "压力测试与 UI 一致性验证填充项：" : "UI stress-test & consistency filler item: ") + key;
        const char* dPtr = intern(descStr);

        auto& st = g_filler_states[key];
        // 按序号轮转控件类型，12 个分支覆盖全部控件
        // Rotate the control type by item index; the 12 branches cover every control
        const int kind = (idx - 1) % 12;
        CrimsonModSettingItem item{};
        switch (kind) {
            case 0: // 开关
            // toggle switch
                // 首次访问时按奇偶初始化状态缓存
                // Lazily init the state cache on first access (even/odd by index)
                if (st.s.empty()) { st.b = (idx % 2 == 0); st.s = "init"; }
                item = crimson::Toggle(kPtr, tPtr, (idx % 2 == 0), dPtr);
                item.current_value = crimson::Value(st.b);
                break;
            case 1: // 浮点滑块
            // float slider
                if (st.s.empty()) { st.f = 0.25f + 0.05f * static_cast<float>(idx % 15); st.s = "init"; }
                item = crimson::Slider(kPtr, tPtr, 0.50f, 0.0f, 1.0f, 0.05f, "%.2f", dPtr);
                item.current_value = crimson::Value(st.f);
                break;
            case 2: // 整数滑块
            // int slider
                if (st.s.empty()) { st.i = 10 + (idx % 90); st.s = "init"; }
                item = crimson::IntSlider(kPtr, tPtr, 50, 0, 100, 5, "%d%%", dPtr);
                item.current_value = crimson::Value(st.i);
                break;
            case 3: // 数字输入框
            // number input
                if (st.s.empty()) { st.i = 100 + idx; st.s = "init"; }
                item = crimson::Number(kPtr, tPtr, 100.0f, 0.0f, 999.0f, 1.0f, true, "%d", dPtr);
                item.current_value = crimson::Value(st.i);
                break;
            case 4: // 下拉框，默认选中第 2 项
            // dropdown with default index 1
                if (st.s.empty()) { st.i = idx % 4; st.s = "init"; }
                item = crimson::Dropdown(kPtr, tPtr, 1, zh ? kOptsZh : kOptsEn, dPtr);
                item.current_value = crimson::Value(st.i);
                break;
            case 5: // 下拉框，默认选中第 1 项
            // dropdown with default index 0
                if (st.s.empty()) { st.i = idx % 4; st.s = "init"; }
                item = crimson::Dropdown(kPtr, tPtr, 0, zh ? kOptsZh : kOptsEn, dPtr);
                item.current_value = crimson::Value(st.i);
                break;
            case 6: // 按钮
            // button
                item = crimson::Button(kPtr, tPtr, zh ? "执行" : "Run", dPtr);
                break;
            case 7: // 单行文本
            // single-line text
                if (st.s.empty()) { st.s = std::string("Sample_") + std::to_string(idx); }
                item = crimson::Text(kPtr, tPtr, intern(st.s), 64, dPtr);
                item.current_value = crimson::Value(intern(st.s));
                break;
            case 8: // 多行文本
            // multiline text
                if (st.s.empty()) { st.s = std::string("Note ") + std::to_string(idx) + "\nDetail line"; }
                item = crimson::MultilineText(kPtr, tPtr, intern(st.s), 256, dPtr);
                item.current_value = crimson::Value(intern(st.s));
                break;
            case 9: // 日期
            // date picker
                if (st.s.empty()) { st.s = "2026-11-21"; }
                item = crimson::Date(kPtr, tPtr, "2026-11-21", dPtr);
                item.current_value = crimson::Value(intern(st.s));
                break;
            case 10: // 时间
            // time picker
                if (st.s.empty()) { st.s = "12:30:00"; }
                item = crimson::Time(kPtr, tPtr, "12:30:00", dPtr);
                item.current_value = crimson::Value(intern(st.s));
                break;
            // 手柄按键绑定（每 24 项一个）与颜色选择器
            // keybind (one per 24 items) and color picker
            case 11:
            default:
                // 每 24 项插入一个 Keybind，其余为颜色选择器
                // insert a Keybind every 24 items, color pickers otherwise
                if (idx % 24 == 12) {
                    if (st.s.empty()) { st.s = "F5"; st.c = { 249, 213, 152, 255 }; }
                    item = crimson::Keybind(kPtr, tPtr, "F5", dPtr);
                    item.current_value = crimson::Value(intern(st.s));
                } else {
                    if (st.s.empty()) {
                        st.s = "init";
                        // 由 idx 派生的伪随机 RGBA 颜色
                        // pseudo-random RGBA color derived from idx
                        st.c = {
                            static_cast<uint8_t>(80 + (idx * 17) % 175),
                            static_cast<uint8_t>(90 + (idx * 29) % 165),
                            static_cast<uint8_t>(100 + (idx * 43) % 155),
                            255
                        };
                    }
                    item = crimson::Color(kPtr, tPtr, st.c, dPtr);
                    item.current_value = crimson::Value(st.c);
                }
                break;
        }
        items.push_back(item);
    }
}

// 导出回调：按页签 key 与语言构建设置项与分区（按需懒加载）
// Exported callback: builds setting items and sections for the given tab key and language (lazy, on demand)
int SampleGetTabContent(const char* tab_key, const char* lang_code, CrimsonModTabContent* out_content, void*) {
    if (!tab_key || !out_content) return 0;
    const bool zh = IsZhCn(lang_code);

    static const char* kDemoStyles[] = { "Classic Gold", "Crimson Red", "Azure Blue" };
    static const char* kPresetModes[] = { "Balanced", "Performance", "Minimal" };
    // thread_local 工作缓冲：每次调用清空重建，返回给宿主的指针在本线程内有效
    // thread_local work buffers: cleared and rebuilt per call; pointers handed to the host stay valid on this thread
    static thread_local std::deque<std::string> s_pool;
    static thread_local std::vector<CrimsonModSettingItem> s_items;
    static thread_local std::vector<CrimsonModSection> s_sections;
    s_pool.clear();
    s_items.clear();
    s_sections.clear();

    // 字符串驻留到 s_pool，保证 const char* 在本次调用内有效
    // Intern strings into s_pool so the const char* stays valid for this call
    auto intern = [&](std::string s) -> const char* {
        s_pool.push_back(std::move(s));
        return s_pool.back().c_str();
    };

    // 常规页签：覆盖全部原生控件类型
    // General tab: covers every native control type
    if (std::strcmp(tab_key, "tab_general") == 0) {
        auto it0 = crimson::Toggle("General.Enabled", zh ? "启用演示覆盖层" : "Enable Demo Overlay", false,
                                   zh ? "在游戏画面上显示演示信息面板。" : "Shows a demo info panel on the game screen.");
        it0.current_value = crimson::Value(g_demo_enabled);
        s_items.push_back(it0);

        s_items.push_back(crimson::Button("General.ResetAll", zh ? "恢复默认" : "Reset Defaults", "Reset",
                                          zh ? "将所有示例模组设置恢复为默认值。" : "Restores all sample mod settings to defaults."));

        auto it2 = crimson::Number("General.Scale", zh ? "渲染缩放 (%)" : "Render Scale (%)", 100.0f, 50.0f, 200.0f, 5.0f, true, "%d%%",
                                   zh ? "支持左右步进或直接输入数字。" : "Supports stepping or direct numeric input.");
        it2.current_value = crimson::Value(g_scale_num);
        s_items.push_back(it2);

        auto it3 = crimson::Dropdown("General.Preset", zh ? "预设模式" : "Preset Mode", 0, kPresetModes,
                                     zh ? "保存后提示重启游戏生效的示例。" : "Demonstrates a game restart notice after saving changes.");
        it3.requires_restart = 1;
        it3.current_value = crimson::Value(g_preset_mode);
        s_items.push_back(it3);
        s_items.push_back(crimson::Button("General.ApplyPreset", zh ? "应用预设" : "Apply Preset", zh ? "应用" : "Apply",
                                          zh ? "独立动作按钮示例。" : "Standalone action button."));

        auto it4 = crimson::Text("General.Label", zh ? "自定义标签 (单行文本)" : "Custom Label (Text)", "Crimson", 32,
                                 zh ? "单行文本输入框示例（无边框无背景）。" : "Single-line borderless text input.");
        it4.current_value = crimson::Value(g_label.c_str());
        s_items.push_back(it4);

        auto it5 = crimson::MultilineText("General.Notes", zh ? "备注 (多行文本)" : "Notes (Multiline)", "Line 1\nLine 2", 512,
                                          zh ? "支持 Enter 换行、IME 与剪贴板的多行文本。" : "Multiline text input with IME & clipboard.");
        it5.current_value = crimson::Value(g_notes.c_str());
        s_items.push_back(it5);

        auto it6 = crimson::Date("General.Date", zh ? "计划日期" : "Schedule Date", "2026-11-21",
                                 zh ? "点击或左右调整年/月/日。" : "Adjust YYYY-MM-DD segments or edit directly.");
        it6.current_value = crimson::Value(g_date.c_str());
        s_items.push_back(it6);

        auto it7 = crimson::Time("General.Time", zh ? "计划时间" : "Schedule Time", "11:30:00",
                                 zh ? "点击或左右调整时/分/秒。" : "Adjust HH:MM:SS segments or edit directly.");
        it7.current_value = crimson::Value(g_time.c_str());
        s_items.push_back(it7);

        auto it8 = crimson::GamepadBind("General.Hotkey", zh ? "切换覆盖层快捷键 (手柄)" : "Toggle Overlay Gamepad Combo", "LeftTrigger,RightTrigger",
                                        zh ? "支持手柄组合键与原生按键图标展示。" : "Gamepad combo hotkey preview & capture.");
        it8.current_value = crimson::Value(g_hotkey.c_str());
        s_items.push_back(it8);

        auto it8k = crimson::Keybind("General.DemoHotkey", zh ? "切换覆盖层快捷键 (键盘)" : "Toggle Overlay Keyboard Hotkey", "F2",
                                     zh ? "默认 F2，控制测试模组叠加层的显示与隐藏。" : "Default F2, toggles test mod overlay visibility.");
        it8k.current_value = crimson::Value(g_demo_hotkey.c_str());
        s_items.push_back(it8k);

        auto it8t = crimson::Keybind("General.ToastDemo", zh ? "触发 Toast 通知 (键盘)" : "Trigger Toast (Keyboard)", "F9",
                                     zh ? "依次演示短消息、面板通知，以及事件通知的成功、警告、失败状态。"
                                        : "Cycles the short message, the panel notice and the event success, warning and error states.");
        it8t.current_value = crimson::Value(g_toast_hotkey.c_str());
        s_items.push_back(it8t);

        auto itEmpty = crimson::EmptyRow("General.EmptyAction", zh ? "空设置行示例" : "Empty Row Example",
                                         zh ? "演示整行可点击激活的空设置行（无右侧控件）。" : "Demonstrates clickable empty setting row (no right control).");
        s_items.push_back(itEmpty);

        // 动态标题示例项
        // dynamic title demo item
        const std::string dynTitle = zh
            ? ("动态状态标题 [覆盖层: " + std::string(g_demo_enabled ? "开启" : "关闭") + " | 计数: " + std::to_string(g_dynamic_click_count) + "]")
            : ("Dynamic Status Title [Overlay: " + std::string(g_demo_enabled ? "ON" : "OFF") + " | Hits: " + std::to_string(g_dynamic_click_count) + "]");
        s_items.push_back(crimson::Button(
            "General.DynamicTitle",
            intern(dynTitle),
            zh ? "刷新标题" : "Refresh",
            zh ? "点击此按钮或切换上方开关时，会立即更新此项标题。"
               : "Clicking this button or toggling above immediately updates this title."));

        // 第三层自绘页面启动按钮与自绘配置行示例
        // Third-level custom page open button and custom-row item demo
        s_items.push_back(crimson::Button("General.OpenCustomPage",
                                          zh ? "打开自绘三级页面" : "Open Custom Page",
                                          zh ? "打开" : "Open",
                                          zh ? "打开由本模组完全自绘的第三层全屏页面。"
                                             : "Opens a third-level full-screen page completely custom-drawn by this mod."));

        s_items.push_back(crimson::CustomRow("General.CustomWaveform",
                                            zh ? "自绘波形条目" : "Custom Waveform Row",
                                            80.0f,
                                            zh ? "本条目高度由模组决定，内容完全由模组自绘。"
                                               : "Height determined by mod, contents fully custom-rendered.", true));

        // 实时全画幅 3D 画面 & 多路流式图像压力测试行
        // Full-frame live 3D scene & multi-stream dynamic image stress test row
        s_items.push_back(crimson::CustomRow("General.DynamicImagePreview",
                                            zh ? "动态图像测试 & 全画幅 3D 画面" : "Dynamic Image & Full-Frame 3D Scene",
                                            340.0f,
                                            zh ? "使用 update_image 每帧原地更新全画幅 960x540 3D 场景与两路 256x256 画中画。"
                                               : "Updates a full-frame 960x540 3D scene and two 256x256 PIP streams in place via update_image.",
                                            true));

        // 可变形动态设置项测试（初始为开关）
        // Thoroughly transformable dynamic setting item demo (toggle initially)
        auto dynItem = crimson::Toggle("General.DynamicItem",
                                       zh ? "动态可变选项 (当前: 开关)" : "Dynamic Item (Current: Toggle)",
                                       true,
                                       zh ? "点击下方按钮将调用 UpdateItem 彻底修改为滑块或下拉框。"
                                          : "Clicking the button below will thoroughly transform this via UpdateItem.");
        dynItem.current_value = crimson::Value(true);
        s_items.push_back(dynItem);

        // 触发彻底变形更新的按钮
        // Button triggering thorough item update
        s_items.push_back(crimson::Button("General.TransformItem",
                                          zh ? "彻底修改选项数据" : "Thoroughly Transform Item",
                                          zh ? "变形" : "Transform",
                                          zh ? "立即修改选项的控件类型、值、约束与标题。"
                                             : "Immediately updates the item's type, value, constraints and title."));

        // [GameHTML] settingsview.html:275-297 SettingButton；modalmessage.thtml:28-60：独立按钮示范当前 v1 弹窗接口。
        // [GameHTML] settingsview.html:275-297 SettingButton; modalmessage.thtml:28-60: separate buttons demonstrate current v1 dialogs.
        g_dialog_demo.chinese = zh;
        s_items.push_back(crimson::Button("General.ShowDialog", zh ? "独立弹窗示例" : "Standalone Dialog",
            zh ? "打开" : "Open", zh ? "显示确认弹窗，并通过回调更新下方结果。" : "Show a confirmation dialog and update the result through its callback."));
        s_items.push_back(crimson::Button("General.ShowHoldDialog", zh ? "长按确认弹窗" : "Hold-to-Confirm Dialog",
            zh ? "打开" : "Open", zh ? "长按确认 1 秒，取消按钮可直接点击。" : "Hold Confirm for one second; Cancel responds to a click."));
        g_knowledge_demo.chinese = zh;
        s_items.push_back(crimson::Button("General.ShowKnowledge", zh ? "知识弹窗示例" : "Knowledge Popup",
            zh ? "打开" : "Open",
            zh ? "复用游戏原生知识信息面板样式，插入模组生成的 320×320 图片。"
               : "Reuses the native knowledge information panel style and inserts a mod-generated 320x320 image."));
        s_items.push_back(crimson::Button("General.ShowKnowledgeNoImage", zh ? "知识弹窗（无图片）" : "Knowledge Popup Without Image",
            zh ? "打开" : "Open",
            zh ? "同一知识弹窗省略图片，用于对比文字自适应高度。" : "The same popup without an image to compare automatic text height."));
        s_items.push_back(KnowledgeResultItem(zh));
        s_items.push_back(DialogResultItem(zh));
        // [GameHTML] settingsview.html:275-297 SettingButton：三个示例入口各占一行。
        // [GameHTML] settingsview.html:275-297 SettingButton: each of the three demo actions occupies its own row.
        s_items.push_back(crimson::Button("General.SingleInput", zh ? "单行输入弹窗" : "Single Line Input Dialog", zh ? "打开" : "Open"));
        s_items.push_back(crimson::Button("General.MultilineInput", zh ? "多行输入弹窗" : "Multiline Input Dialog", zh ? "打开" : "Open"));
        s_items.push_back(crimson::LongText("General.SingleInputResult", zh ? "单行输入结果" : "Single Line Result", g_input_demo.single.c_str()));
        s_items.push_back(crimson::LongText("General.MultilineInputResult", zh ? "多行输入结果" : "Multiline Result", g_input_demo.multiline.c_str()));
        s_items.push_back(crimson::Button("General.TransparentPage", zh ? "透明背景三级页面" : "Transparent Custom Page", zh ? "打开" : "Open"));
        s_items.push_back(crimson::LongText("General.PerfChart", zh ? "性能折线图示例" : "Performance Chart Example", ""));
        const uint32_t coreCount = static_cast<uint32_t>(s_items.size());

        // 新增高级控件演示分组（支持折叠，涵盖确认按钮、多选复选、范围双滑块、进度条、状态徽章、表格与全屏文件浏览/保存）
        // New advanced controls showcase section (collapsible; covers confirm button, multi-select, range slider, progress bar, status badges, table and full-screen file browser/save)
        const uint32_t advStart = static_cast<uint32_t>(s_items.size());
        {
            // 1. 带自定义确认弹窗的按钮
            // 1. Button with custom confirmation modal
            auto btnConfirm = crimson::Button(
                "General.ConfirmDanger",
                zh ? "清理测试缓存（带弹窗确认）" : "Purge Test Cache (Confirm)",
                zh ? "清理" : "Purge",
                zh ? "点击后先弹出游戏原生风格的确认弹窗，可自定义提示正文与是/否按钮文案。"
                   : "Opens a game-native confirmation modal with custom prompt and Yes/No labels before executing.");
            btnConfirm.constraints.confirm_title = zh ? "确认清理缓存" : "Confirm Cache Purge";
            btnConfirm.constraints.confirm_message = zh ? "确定要立即清理全部测试缓存吗？此操作演示按钮的自定义确认弹窗属性。"
                                                        : "Are you sure you want to purge all test cache? Demonstrates custom button confirm modal.";
            btnConfirm.constraints.confirm_yes_text = zh ? "立即清理" : "Yes, Purge";
            btnConfirm.constraints.confirm_no_text = zh ? "暂不清理" : "Keep Cache";
            s_items.push_back(btnConfirm);

            // 2. 多选复选组演示，只修改示例状态。
            // 2. Multi-select checkbox group
            static const char* kMultiOptsZh[] = { "显示主线标记", "显示支线标记", "显示采集点", "显示传送点" };
            static const char* kMultiOptsEn[] = { "Main Quests", "Side Quests", "Gathering Nodes", "Fast Travel" };
            CrimsonModSettingItem multi{};
            multi.key = "General.MultiFlags";
            multi.title = zh ? "地图标记（多选演示）" : "Map Markers (Multi-select Demo)";
            multi.description = zh ? "展开后点击选项行可勾选或取消；键盘或手柄可用确认键切换。此项仅演示多选交互，不会改变游戏地图。"
                                   : "Expand and click an option row to select or clear it, or use the keyboard or gamepad confirm button. This demonstrates selection only and does not change the game map.";
            multi.control_type = CRIMSON_CONTROL_MULTI_SELECT;
            multi.default_value = crimson::Value(5);
            multi.current_value = crimson::Value(g_multi_flags);
            multi.constraints.options = zh ? kMultiOptsZh : kMultiOptsEn;
            multi.constraints.option_count = 4;
            s_items.push_back(multi);

            // 3. 范围双滑块（min ~ max）
            // 3. Dual-thumb range slider (min ~ max)
            CrimsonModSettingItem range{};
            range.key = "General.SpawnRange";
            range.title = zh ? "随机刷新距离区间 (m)" : "Spawn Distance Range (m)";
            range.description = zh ? "单行双游标滑块：鼠标拖动最近游标，键盘/手柄按确认键切换调节下界或上界。"
                                   : "Dual-thumb range slider: drag nearest thumb with mouse, or press Activate to switch min/max thumb.";
            range.control_type = CRIMSON_CONTROL_RANGE_SLIDER;
            range.default_value = crimson::Value("15,65");
            range.current_value = crimson::Value(g_spawn_range.c_str());
            range.constraints.min_value = 0.0f;
            range.constraints.max_value = 100.0f;
            range.constraints.step = 5.0f;
            range.constraints.is_integer = 1;
            s_items.push_back(range);

            // 4. 只读进度指示条（支持自定义填充文本与语义色调）
            // 4. Read-only progress bar (custom overlay text and semantic tone)
            CrimsonModSettingItem prog{};
            prog.key = "General.LoadProgress";
            prog.title = zh ? "资源预热进度" : "Asset Warmup Progress";
            prog.description = zh ? "只读进度条控件，支持自定义填充文本与语义色调。" : "Read-only progress bar with custom fill text and semantic tone.";
            prog.control_type = CRIMSON_CONTROL_PROGRESS_BAR;
            prog.default_value = crimson::Value(72.0f);
            prog.current_value = crimson::Value(72.0f);
            prog.constraints.min_value = 0.0f;
            prog.constraints.max_value = 100.0f;
            prog.constraints.status_tone = CRIMSON_STATUS_OK;
            prog.constraints.overlay_text = zh ? "72% — 已就绪" : "72% — Ready";
            prog.read_only = 1;
            s_items.push_back(prog);

            // 5. 只读状态徽章（正常绿 / 降级黄 / 失败红）
            // 5. Read-only status badges (green OK / yellow warning / red error)
            CrimsonModSettingItem stOk{};
            stOk.key = "General.StatusOk";
            stOk.title = zh ? "渲染 Hook 状态" : "Render Hook Status";
            stOk.description = zh ? "只读状态徽章（绿色正常）。" : "Read-only status badge (green OK).";
            stOk.control_type = CRIMSON_CONTROL_STATUS_BADGE;
            stOk.default_value = crimson::Value(zh ? "正常 (DX12)" : "Active (DX12)");
            stOk.current_value = stOk.default_value;
            stOk.constraints.status_tone = CRIMSON_STATUS_OK;
            stOk.read_only = 1;
            s_items.push_back(stOk);

            CrimsonModSettingItem stWarn{};
            stWarn.key = "General.StatusWarn";
            stWarn.title = zh ? "输入法桥接状态" : "IME Bridge Status";
            stWarn.description = zh ? "只读状态徽章（黄色降级）。" : "Read-only status badge (yellow warning).";
            stWarn.control_type = CRIMSON_CONTROL_STATUS_BADGE;
            stWarn.default_value = crimson::Value(zh ? "降级 (兼容模式)" : "Degraded (Fallback)");
            stWarn.current_value = stWarn.default_value;
            stWarn.constraints.status_tone = CRIMSON_STATUS_WARNING;
            stWarn.read_only = 1;
            s_items.push_back(stWarn);

            CrimsonModSettingItem stErr{};
            stErr.key = "General.StatusErr";
            stErr.title = zh ? "实验性签名契约" : "Experimental Signature";
            stErr.description = zh ? "只读状态徽章（红色失败）。" : "Read-only status badge (red error).";
            stErr.control_type = CRIMSON_CONTROL_STATUS_BADGE;
            stErr.default_value = crimson::Value(zh ? "未命中 (已安全停用)" : "Failed (Fail-Closed)");
            stErr.current_value = stErr.default_value;
            stErr.constraints.status_tone = CRIMSON_STATUS_ERROR;
            stErr.read_only = 1;
            s_items.push_back(stErr);

            // 6. 结构化表格控件
            // 6. Structured table control
            static const char* kTblHeadersZh[] = { "模块", "状态", "耗时" };
            static const char* kTblHeadersEn[] = { "Module", "Status", "Latency" };
            static const char* kTblCellsZh[] = {
                "DXGI Present", "已安装", "0.08 ms",
                "TSF 输入法",   "UI-Less", "0.02 ms",
                "配置持久化",   "异步写回", "0.15 ms"
            };
            static const char* kTblCellsEn[] = {
                "DXGI Present", "Installed", "0.08 ms",
                "TSF IME",      "UI-Less",   "0.02 ms",
                "Config Store", "Async I/O", "0.15 ms"
            };
            CrimsonModSettingItem tbl{};
            tbl.key = "General.DiagTable";
            tbl.title = zh ? "诊断状态表（表格控件）" : "Diagnostics Table";
            tbl.description = zh ? "结构化只读表格控件，支持自定义列头与多行单元格。" : "Structured read-only table control with headers and rows.";
            tbl.control_type = CRIMSON_CONTROL_TABLE;
            tbl.constraints.table_headers = zh ? kTblHeadersZh : kTblHeadersEn;
            tbl.constraints.table_column_count = 3;
            tbl.constraints.table_cells = zh ? kTblCellsZh : kTblCellsEn;
            tbl.constraints.table_row_count = 3;
            tbl.read_only = 1;
            s_items.push_back(tbl);

            // 大表演示保留 600 行，并覆盖显式换行和长文本自动折行；回调返回后存储仍有效。
            // The large-table example retains 600 rows with explicit newlines and wrapped text; storage survives the callback.
            static std::vector<std::string> largeTableText;
            static std::vector<const char*> largeTableCells;
            largeTableText.clear();
            largeTableCells.clear();
            largeTableText.reserve(1800);
            for (unsigned r = 0; r < 600; ++r) {
                largeTableText.push_back(std::to_string(r + 1));
                largeTableText.push_back(zh ? "首行\n第二行" : "First line\nSecond line");
                largeTableText.push_back(zh ? "这一列展示较长的文本，应该按照列宽自动换行，并且完整显示在同一个单元格中。"
                    : "This longer cell wraps to the column width and remains fully readable within the same table row.");
            }
            for (const auto& text : largeTableText) largeTableCells.push_back(text.c_str());
            CrimsonModSettingItem largeTable = tbl;
            largeTable.key = "General.LargeTable";
            largeTable.title = zh ? "600 行表格" : "600 row table";
            largeTable.description = zh ? "滚动浏览全部 600 行，列内换行与行高自动适配。" : "Scroll through all 600 rows with wrapping cells and automatic row heights.";
            static const char* largeHeadersZh[]{"序号", "换行", "说明"};
            static const char* largeHeadersEn[]{"Number", "Newlines", "Description"};
            largeTable.constraints.table_headers = zh ? largeHeadersZh : largeHeadersEn;
            largeTable.constraints.table_cells = largeTableCells.data();
            largeTable.constraints.table_row_count = 600;
            s_items.push_back(largeTable);

            // 7. 全屏游戏设置风格文件浏览 / 文件夹选择 / 文件保存（含覆盖确认）
            // 7. Full-screen game-settings-styled file open / folder select / file save (with overwrite confirm)
            CrimsonModSettingItem fpOpen{};
            fpOpen.key = "General.OpenConfigFile";
            fpOpen.title = zh ? "浏览配置文件（打开文件）" : "Browse Config File (Open)";
            fpOpen.description = zh ? "打开全屏原生风格文件浏览器选择 .ini / .json 文件。" : "Opens full-screen native file browser for .ini / .json files.";
            fpOpen.control_type = CRIMSON_CONTROL_FILE_PATH;
            fpOpen.default_value = crimson::Value("");
            fpOpen.current_value = crimson::Value(g_open_file_path.c_str());
            fpOpen.constraints.file_dialog_mode = CRIMSON_FILE_OPEN;
            fpOpen.constraints.file_filter = ".ini;.json;.txt";
            s_items.push_back(fpOpen);

            CrimsonModSettingItem fpDir{};
            fpDir.key = "General.SelectExportDir";
            fpDir.title = zh ? "导出目录（选择文件夹）" : "Export Directory (Select Folder)";
            fpDir.description = zh ? "使用全屏原生风格文件浏览器选择目标文件夹。" : "Select a destination folder using the full-screen native browser.";
            fpDir.control_type = CRIMSON_CONTROL_FILE_PATH;
            fpDir.default_value = crimson::Value("");
            fpDir.current_value = crimson::Value(g_export_folder_path.c_str());
            fpDir.constraints.file_dialog_mode = CRIMSON_FILE_SELECT_FOLDER;
            s_items.push_back(fpDir);

            CrimsonModSettingItem fpSave{};
            fpSave.key = "General.SavePresetFile";
            fpSave.title = zh ? "保存预设文件（含覆盖确认）" : "Save Preset File (Overwrite Confirm)";
            fpSave.description = zh ? "支持输入新文件名或选择已有文件，覆盖已有文件时弹出原生确认弹窗。"
                                    : "Supports entering a filename or picking an existing file with native overwrite confirmation.";
            fpSave.control_type = CRIMSON_CONTROL_FILE_PATH;
            fpSave.default_value = crimson::Value("");
            fpSave.current_value = crimson::Value(g_save_preset_path.c_str());
            fpSave.constraints.file_dialog_mode = CRIMSON_FILE_SAVE;
            fpSave.constraints.confirm_overwrite = 1;
            fpSave.constraints.file_filter = ".ini;.json";
            s_items.push_back(fpSave);
        }
        const uint32_t advCount = static_cast<uint32_t>(s_items.size()) - advStart;
        const uint32_t fillerStart = static_cast<uint32_t>(s_items.size());
        AppendFillerItems(s_items, s_pool, "General.Filler", "常规测试项", "General Filler", 90, zh);

        // 切分为 4 个分区：核心项、可折叠的高级新控件演示区、以及两批填充项（第二批默认折叠）
        // Split into 4 sections: core items, collapsible new-controls showcase, and two filler batches (collapsible)
        s_sections.push_back({ "sec_core", zh ? "核心选项" : "Core Options", s_items.data(), coreCount, 0, 0, {0, 0} });
        s_sections.push_back({ "sec_new_controls", zh ? "新控件与交互演示（可折叠）" : "New Controls Showcase (Collapsible)", s_items.data() + advStart, advCount, 1, 0, {0, 0} });
        s_sections.push_back({ "sec_gen_filler_a", zh ? "常规批量测试 (1-45)" : "General Batch A (1-45)", s_items.data() + fillerStart, 45, 1, 0, {0, 0} });
        s_sections.push_back({ "sec_gen_filler_b", zh ? "常规批量测试 (46-90，默认折叠)" : "General Batch B (46-90, Collapsed)", s_items.data() + fillerStart + 45, 45, 1, 1, {0, 0} });
    // 视觉页签：透明度、颜色主题、自定义颜色与叠加层字体
    // Visuals tab: opacity, color theme, custom color and overlay font
    } else if (std::strcmp(tab_key, "tab_visuals") == 0) {
        auto v0 = crimson::Slider("Visuals.Opacity", zh ? "覆盖层透明度" : "Overlay Opacity", 0.85f, 0.1f, 1.0f, 0.05f, "%.2f",
                                  zh ? "调整演示覆盖层的透明度 (0.1 - 1.0)。" : "Adjusts transparency of the demo overlay (0.1 - 1.0).");
        v0.current_value = crimson::Value(g_demo_opacity);
        s_items.push_back(v0);

        auto v1 = crimson::Dropdown("Visuals.Style", zh ? "颜色主题" : "Color Theme", 1, kDemoStyles,
                                    zh ? "选择演示面板的主色调预设。" : "Selects the primary color preset for demo panels.");
        v1.current_value = crimson::Value(g_demo_style);
        s_items.push_back(v1);

        auto v2 = crimson::Color("Visuals.Color", zh ? "强调颜色" : "Accent Color", { 255, 210, 146, 255 },
                                 zh ? "展开可调节 RGBA 通道与十六进制颜色。" : "Expands to RGBA sliders and native Hex input.");
        v2.current_value = crimson::Value(g_demo_color);
        s_items.push_back(v2);

        // [GameHTML] settingsview.html:275-297 SettingButton：字体选择使用宿主提供的独立设置行与全屏选择页。
        // [GameHTML] settingsview.html:275-297 SettingButton: font selection uses the host's separate setting row and full-screen picker.
        static const char* kFontOptions[] = { "Game" };
        auto font = crimson::Item(CRIMSON_CONTROL_FONT, "Visuals.Font", zh ? "叠加层字体" : "Overlay Font", crimson::Value("Auto"));
        font.description = zh ? "选择游戏字体或系统字体，立即应用于演示覆盖层。" : "Choose the game font or a system font for the demo overlay.";
        font.constraints.options = kFontOptions;
        font.constraints.option_count = 1;
        font.constraints.max_length = 256;
        font.current_value = crimson::Value(intern(GetDemoFont().name));
        s_items.push_back(font);

        // 滤镜演示叠加层开关：叠加层在注册线程中注册，这里只负责同步启用状态。
        // Filter demo overlay switch: the layer is registered on the registration thread; this only syncs its enabled state.
        auto vFilterDemo = crimson::Toggle("Visuals.FilterDemo", zh ? "滤镜演示叠加层" : "Filter Demo Overlay", true,
            zh ? "在游戏画面上绘制图层滤镜、混合模式、渐变、游戏帧底图模糊与离屏表面演示面板。"
               : "Draws layer-filter, blend-mode, gradient, game-frame-backdrop and offscreen-surface demo panels over the game screen.");
        vFilterDemo.current_value = crimson::Value(g_filter_demo_enabled);
        s_items.push_back(vFilterDemo);
        const uint32_t appearanceCount = static_cast<uint32_t>(s_items.size());
        AppendFillerItems(s_items, s_pool, "Visuals.Filler", "视觉测试项", "Visuals Filler", 100, zh);

        s_sections.push_back({ "sec_appearance", zh ? "外观设置" : "Appearance", s_items.data(), appearanceCount });
        s_sections.push_back({ "sec_vis_filler_a", zh ? "着色与材质测试 (1-50)" : "Shader & Material Batch A", s_items.data() + appearanceCount, 50 });
        s_sections.push_back({ "sec_vis_filler_b", zh ? "着色与材质测试 (51-100)" : "Shader & Material Batch B", s_items.data() + appearanceCount + 50, 50 });
    // 玩法与战斗页签：纯填充项
    // Gameplay tab: filler items only
    } else if (std::strcmp(tab_key, "tab_gameplay") == 0) {
        AppendFillerItems(s_items, s_pool, "Gameplay.Filler", "战斗与操作项", "Gameplay Option", 105, zh);
        s_sections.push_back({ "sec_gp_a", zh ? "战斗辅助 (1-55)" : "Combat Assist (1-55)", s_items.data(), 55 });
        s_sections.push_back({ "sec_gp_b", zh ? "探索与交互 (56-105)" : "Exploration & Interaction (56-105)", s_items.data() + 55, 50 });
    // 杂项与工具页签：纯填充项
    // Misc and tools tab: filler items only
    } else if (std::strcmp(tab_key, "tab_misc") == 0) {
        AppendFillerItems(s_items, s_pool, "Misc.Filler", "杂项与工具项", "Misc & Tools Option", 105, zh);
        s_sections.push_back({ "sec_misc_a", zh ? "实用工具 (1-55)" : "Utilities (1-55)", s_items.data(), 55 });
        s_sections.push_back({ "sec_misc_b", zh ? "其他选项 (56-105)" : "Other Options (56-105)", s_items.data() + 55, 50 });
    // 音频与性能页签：纯填充项
    // Audio and performance tab: filler items only
    } else if (std::strcmp(tab_key, "tab_audio_perf") == 0) {
        AppendFillerItems(s_items, s_pool, "AudioPerf.Filler", "性能与音频项", "Audio & Perf Option", 105, zh);
        s_sections.push_back({ "sec_ap_a", zh ? "帧率与渲染管线 (1-55)" : "Framerate & Pipeline (1-55)", s_items.data(), 55 });
        s_sections.push_back({ "sec_ap_b", zh ? "音效与反馈 (56-105)" : "Audio & Feedback (56-105)", s_items.data() + 55, 50 });
    // 关于页签：长文本许可证加诊断填充项
    // About tab: long-text license plus diagnostic filler items
    } else if (std::strcmp(tab_key, "tab_about") == 0) {
        s_items.push_back(crimson::LongText("About.License", zh ? "MIT 许可证与压力测试说明" : "MIT License & Stress Test Info",
                                            zh ? "示例演示模组 v1.0.0\n本模组共注册 6 个页签、超过 500 个设置项，覆盖全部原生控件与动态标题刷新。"
                                               : "Sample Demo Mod v1.0.0\nRegisters 6 tabs and 500+ settings covering all controls and dynamic title updates."));
        AppendFillerItems(s_items, s_pool, "About.Filler", "诊断与统计项", "Diagnostic Item", 20, zh);
        s_sections.push_back({ "sec_about", zh ? "关于" : "About", s_items.data(), 1 });
        s_sections.push_back({ "sec_about_diag", zh ? "扩展信息" : "Extended Info", s_items.data() + 1, 20 });
    } else {
        return 0; // 未知页签 key
        // unknown tab key
    }

    out_content->sections = s_sections.data();
    out_content->section_count = static_cast<uint32_t>(s_sections.size());
    return 1;
}

// 通过宿主 API 实时刷新动态标题项
// Refresh the dynamic title item live via the host API
void UpdateDynamicTitle() {
    const std::string title = "Dynamic Status Title [Overlay: " + std::string(g_demo_enabled ? "ON" : "OFF") +
                              " | Hits: " + std::to_string(g_dynamic_click_count) + "]";
    auto btn = crimson::Button("General.DynamicTitle", title.c_str(), "Refresh", "Dynamic title button");
    g_mod.UpdateItem("tab_general", btn);
}

// 导出回调：设置变更时同步到全局状态
// Exported callback: sync the changed setting into the global state
void SampleOnSettingChanged(const char*, const char* key, const CrimsonSettingValue* new_value, void*) {
    if (!key || !new_value) return;
    if (std::strcmp(key, "General.Enabled") == 0 && new_value->type == CRIMSON_VALUE_BOOL) {
        g_demo_enabled = (new_value->bool_val != 0);
        SetDemoOverlayEnabled(g_demo_enabled);
        UpdateDynamicTitle();
    } else if (std::strcmp(key, "General.Scale") == 0 && new_value->type == CRIMSON_VALUE_INT) {
        g_scale_num = new_value->int_val;
    } else if (std::strcmp(key, "General.Preset") == 0 && new_value->type == CRIMSON_VALUE_INT) {
        g_preset_mode = new_value->int_val;
    } else if (std::strcmp(key, "General.Label") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_label = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.Notes") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_notes = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.Date") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_date = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.Time") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_time = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.Hotkey") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_hotkey = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.DemoHotkey") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_demo_hotkey = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.ToastDemo") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_toast_hotkey = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.MultiFlags") == 0 && new_value->type == CRIMSON_VALUE_INT) {
        g_multi_flags = new_value->int_val;
    } else if (std::strcmp(key, "General.SpawnRange") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_spawn_range = new_value->str_val ? new_value->str_val : "15,65";
    } else if (std::strcmp(key, "General.OpenConfigFile") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_open_file_path = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.SelectExportDir") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_export_folder_path = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.SavePresetFile") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        g_save_preset_path = new_value->str_val ? new_value->str_val : "";
    } else if (std::strcmp(key, "General.EmptyAction") == 0) {
        ++g_button_handler_count;
    } else if (std::strcmp(key, "Visuals.Opacity") == 0 && new_value->type == CRIMSON_VALUE_FLOAT) {
        g_demo_opacity = new_value->float_val;
    } else if (std::strcmp(key, "Visuals.Style") == 0 && new_value->type == CRIMSON_VALUE_INT) {
        g_demo_style = new_value->int_val;
    } else if (std::strcmp(key, "Visuals.Color") == 0 && new_value->type == CRIMSON_VALUE_COLOR) {
        g_demo_color = new_value->color_val;
    } else if (std::strcmp(key, "Visuals.Font") == 0 && new_value->type == CRIMSON_VALUE_STRING) {
        SetDemoFont(new_value->str_val);
    } else if (std::strcmp(key, "Visuals.FilterDemo") == 0 && new_value->type == CRIMSON_VALUE_BOOL) {
        g_filter_demo_enabled = (new_value->bool_val != 0);
        SetFilterDemoOverlayEnabled(g_filter_demo_enabled);
    } else {
        // 其余 key 都是填充项：按值类型写入状态缓存
        // Any other key is a filler item: store by value type into the state cache
        auto& st = g_filler_states[key];
        st.s = "init";
        if (new_value->type == CRIMSON_VALUE_BOOL) st.b = (new_value->bool_val != 0);
        else if (new_value->type == CRIMSON_VALUE_INT) st.i = new_value->int_val;
        else if (new_value->type == CRIMSON_VALUE_FLOAT) st.f = new_value->float_val;
        else if (new_value->type == CRIMSON_VALUE_STRING) st.s = new_value->str_val ? new_value->str_val : "";
        else if (new_value->type == CRIMSON_VALUE_COLOR) st.c = new_value->color_val;
    }
}

// 第三层自绘页面进入回调
// Third-level custom page enter callback
void SampleCustomPageEnter(const char*, void*) {
    ++g_custom_page_enter_count;
}

// 第三层自绘页面退出回调
// Third-level custom page exit callback
void SampleCustomPageExit(const char*, void*) {
    ++g_custom_page_exit_count;
}

// [GameCSS] cdcommon_font.css:19 .font-text-sub-white 使用宿主字体，由批次持有文字至同步提交完成。
// [GameCSS] cdcommon_font.css:19 .font-text-sub-white uses host fonts and owns text through synchronous submission.
struct SampleCanvas {
    struct TextRun {
        std::wstring text;
        CrimsonColorRGBA color;
        CrimsonDrawTextParams style;
    };

    crimson::DrawList batch;
    std::deque<TextRun> labels;

    void Rect(SampleBounds bounds, CrimsonColorRGBA color, float radius=0, float stroke=0) {
        if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return;
        batch.Rect({bounds.left,bounds.top}, {bounds.right,bounds.bottom}, {color,stroke}, radius);
    }

    void Label(const wchar_t* text, SampleBounds bounds, CrimsonColorRGBA color, float size, int align=0) {
        if (bounds.right <= bounds.left || bounds.bottom <= bounds.top) return;
        auto& label = labels.emplace_back(TextRun{text, color, {}});
        label.style = {sizeof(CrimsonDrawTextParams), size, &label.color, 0, align, align, nullptr};
        batch.Text({bounds.left,bounds.top}, {bounds.right,bounds.bottom}, label.text.c_str(), &label.style);
    }
};

// 路径命令三档演示：最新 SDK 构建器、旧版 1.1.0 转发层与 C 函数表各画一段折线或填充。
// Three-tier path demo: the latest SDK builder, the legacy 1.1.0 forwarding layer and the C function table
// each draw one polyline or fill, so the example build exercises every entry point of the feature.
// 三个入口提交的命令都进入同一份 GPU 实例列表，与宿主自身的图元一起合成。
// All three entry points land in the same GPU instance list, which the host composes together with its own
// primitives.
void DrawSamplePathDemo(SampleBounds scope, CrimsonColorRGBA strokeColor, CrimsonColorRGBA fillColor) {
    const float baseX = scope.left + 16.0f;
    const float baseY = scope.bottom - 64.0f;

    // 1. 最新 SDK：构建器从起点追加直线与二次曲线，曲线在内部展平为折线点后描边。
    // 1. Latest SDK: the builder appends a line and a quadratic curve from its start point, flattens the curve
    //    into polyline points and strokes the result with round caps and joins.
    // 自己的批次在函数内提交，因此三个入口的命令都落在页面正文之后。
    // The demo submits its own batch here so all three entry points land after the page content.
    crimson::DrawList path;
    path.Path(crimson::Point{baseX, baseY})
        .LineTo(crimson::Point{baseX + 24.0f, baseY - 16.0f})
        .QuadraticTo(crimson::Point{baseX + 40.0f, baseY + 10.0f}, crimson::Point{baseX + 66.0f, baseY - 8.0f})
        .Stroke(strokeColor, 2.0f);
    if (!g_client.Submit(path)) {
        // 提交失败时记录一次可诊断错误，并跳过本帧示例路径。
        // Report a diagnosable failure and skip this frame's sample path.
        g_mod.LogError("The drawing host rejected the sample path batch.", "sample_draw");
        path.Clear();
    }

    // 2. 旧版 1.1.0：同一类点集通过转发层的描边接口提交，圆头与圆角由宿主绘制。
    // 2. Legacy 1.1.0: the same kind of point set goes through the forwarding layer stroke call, and the host
    //    draws the round caps and joins.
    const CrimsonPathPoint trail[] = {{baseX, baseY + 24.0f}, {baseX + 24.0f, baseY + 8.0f},
                                      {baseX + 44.0f, baseY + 28.0f}, {baseX + 66.0f, baseY + 12.0f}};
    if (!g_client.StrokePath(trail, 4, strokeColor, 1.6f))
        g_mod.LogError("The drawing host rejected the sample polyline.", "sample_draw");

    // 3. C 函数表：自己填写 CrimsonDrawCommand 的路径尾字段，再交给 submit_draw_commands。
    // 3. C function table: fill the path tail fields of a CrimsonDrawCommand and hand it to
    //    submit_draw_commands.
    const CrimsonPathPoint wing[] = {{baseX + 84.0f, baseY + 26.0f}, {baseX + 112.0f, baseY + 10.0f},
                                     {baseX + 112.0f, baseY + 34.0f}};
    CrimsonDrawCommand command{};
    command.kind = CRIMSON_DRAW_PATH_FILL;
    command.left = baseX + 84.0f;
    command.top = baseY + 10.0f;
    command.right = baseX + 112.0f;
    command.bottom = baseY + 34.0f;
    command.color = fillColor;
    command.path_points = wing;
    command.path_point_count = 3;
    if (!g_client.Submit(&command, 1))
        g_mod.LogError("The drawing host rejected the sample triangle.", "sample_draw");

    // SDK 网格演示：纹理为预乘 BGRA，几何由 DrawList 复制，纹理在同步 Flush 返回前保持有效。
    // SDK mesh demo: the texture uses premultiplied BGRA, DrawList copies geometry, and the texture stays alive through synchronous Flush.
    static const uint8_t meshTexture[] = {
        32, 190, 245, 255, 32, 190, 245, 255,
        245, 170, 48, 255, 245, 170, 48, 255
    };
    const crimson::Vertex meshVertices[] = {
        {{baseX + 132.0f, baseY + 4.0f}, {255,255,255,255}, {0.0f,0.0f}},
        {{baseX + 174.0f, baseY + 4.0f}, {255,255,255,255}, {1.0f,0.0f}},
        {{baseX + 153.0f, baseY + 38.0f}, {255,255,255,255}, {0.5f,1.0f}}
    };
    const uint32_t meshIndices[] = {0, 1, 2};
    crimson::DrawList mesh;
    if (!mesh.Mesh(meshVertices, 3, meshIndices, 3, meshTexture, 2, 2, 8, sizeof(meshTexture),
                   crimson::Paint{fillColor, 0.0f}) || !g_client.Submit(mesh))
        g_mod.LogError("The drawing host rejected the sample textured mesh.", "sample_draw");
}

// 第三层自绘页面绘制回调：使用绘制命令绘制全屏示波器网格、动态矢量波形与交互控制面板
// Third-level custom page render callback: draws fullscreen oscilloscope grid, dynamic vector waveforms and interactive controls via SDK commands
void SampleCustomPageRender(const char*, const CrimsonCustomRenderContext* ctx, void*) {
    ++g_custom_page_render_count;
    if (!ctx) return;
    SampleCanvas canvas;

    // [GameCSS] settingsview.css:59 全屏内容区域裁剪与背景
    // [GameCSS] settingsview.css:59 fullscreen content bounds and background
    const SampleBounds pageBounds = SampleBounds{ctx->left, ctx->top, ctx->right, ctx->bottom};
    const float pageW = pageBounds.right - pageBounds.left;

    const auto bgPanelBrush = CrimsonColorRGBA{18,17,16,245};
    const auto borderBrush = CrimsonColorRGBA{203,168,114,217};
    const auto goldBrush = CrimsonColorRGBA{249,213,152,255};
    const auto textBrush = CrimsonColorRGBA{242,238,235,242};
    const auto dimTextBrush = CrimsonColorRGBA{160,152,142,204};
    const auto scopeBgBrush = CrimsonColorRGBA{8,16,20,250};
    const auto scopeGridBrush = CrimsonColorRGBA{18,36,44,153};
    const auto waveBrush = CrimsonColorRGBA{69,223,184,242};
    const auto btnBgNormal = CrimsonColorRGBA{28,26,24,230};
    const auto btnBgFocus = CrimsonColorRGBA{55,48,38,242};
    const auto btnBorderNormal = CrimsonColorRGBA{75,68,58,191};
    const auto btnBorderFocus = CrimsonColorRGBA{249,213,152,242};

    // 1. 绘制主面板背景与金边外框
    // 1. Draw main panel backplate and gold border
    canvas.Rect(pageBounds, bgPanelBrush, 4.0f);
    canvas.Rect(pageBounds, borderBrush, 4.0f, 1.5f);

    // 绘制四角 14px 装饰折线（对齐游戏原生对话框面板风格）
    // Draw 14px corner brackets (aligned with native game dialog panel style)
    {
        const float cLen = 14.0f;
        // 左上角
        // Top-left
        canvas.batch.Line(crimson::Point{pageBounds.left, pageBounds.top + cLen}, crimson::Point{pageBounds.left, pageBounds.top}, {goldBrush, 2.5f});
        canvas.batch.Line(crimson::Point{pageBounds.left, pageBounds.top}, crimson::Point{pageBounds.left + cLen, pageBounds.top}, {goldBrush, 2.5f});
        // 右上角
        // Top-right
        canvas.batch.Line(crimson::Point{pageBounds.right - cLen, pageBounds.top}, crimson::Point{pageBounds.right, pageBounds.top}, {goldBrush, 2.5f});
        canvas.batch.Line(crimson::Point{pageBounds.right, pageBounds.top}, crimson::Point{pageBounds.right, pageBounds.top + cLen}, {goldBrush, 2.5f});
        // 左下角
        // Bottom-left
        canvas.batch.Line(crimson::Point{pageBounds.left, pageBounds.bottom - cLen}, crimson::Point{pageBounds.left, pageBounds.bottom}, {goldBrush, 2.5f});
        canvas.batch.Line(crimson::Point{pageBounds.left, pageBounds.bottom}, crimson::Point{pageBounds.left + cLen, pageBounds.bottom}, {goldBrush, 2.5f});
        // 右下角
        // Bottom-right
        canvas.batch.Line(crimson::Point{pageBounds.right - cLen, pageBounds.bottom}, crimson::Point{pageBounds.right, pageBounds.bottom}, {goldBrush, 2.5f});
        canvas.batch.Line(crimson::Point{pageBounds.right, pageBounds.bottom}, crimson::Point{pageBounds.right, pageBounds.bottom - cLen}, {goldBrush, 2.5f});
    }

    // 2. 绘制顶部标题横栏与分割线
    // 2. Draw top title bar and divider line
    {
        {
            const wchar_t* titleStr = L"示例模组自绘三级全屏页面 & Sample Mod Custom 3rd-Level Page";
            canvas.Label(titleStr, SampleBounds{pageBounds.left + 24.0f, pageBounds.top + 16.0f, pageBounds.right - 24.0f, pageBounds.top + 42.0f}, goldBrush, 20);
        }
        {
            const wchar_t* subStr = L"实时矢量示波器与交互式控制台 · 完全由模组接管渲染与输入管线";
            canvas.Label(subStr, SampleBounds{pageBounds.left + 24.0f, pageBounds.top + 44.0f, pageBounds.right - 24.0f, pageBounds.top + 64.0f}, dimTextBrush, 13);
        }
    }
    {
        canvas.batch.Line(crimson::Point{pageBounds.left + 20.0f, pageBounds.top + 72.0f},
                     crimson::Point{pageBounds.right - 20.0f, pageBounds.top + 72.0f}, {borderBrush, 1.0f});
    }

    // 3. 布局左侧示波器与右侧控制面板
    // 3. Layout left oscilloscope and right control panel
    const float contentTop = pageBounds.top + 84.0f;
    const float contentBottom = pageBounds.bottom - 46.0f;
    const float splitX = pageBounds.left + pageW * 0.64f;

    const SampleBounds scopeBounds = SampleBounds{pageBounds.left + 20.0f, contentTop, splitX - 10.0f, contentBottom};
    const SampleBounds panelBounds = SampleBounds{splitX + 10.0f, contentTop, pageBounds.right - 20.0f, contentBottom};

    // 绘制示波器底板与微光网格
    // Draw oscilloscope screen backplate and subtle grid
    canvas.Rect(scopeBounds, scopeBgBrush, 4.0f);
    {
        // 水平网格线
        // Horizontal grid lines
        for (float gy = scopeBounds.top + 36.0f; gy < scopeBounds.bottom - 10.0f; gy += 36.0f) {
            canvas.batch.Line(crimson::Point{scopeBounds.left + 4.0f, gy}, crimson::Point{scopeBounds.right - 4.0f, gy}, {scopeGridBrush, 1.0f});
        }
        // 垂直网格线
        // Vertical grid lines
        for (float gx = scopeBounds.left + 40.0f; gx < scopeBounds.right - 10.0f; gx += 40.0f) {
            canvas.batch.Line(crimson::Point{gx, scopeBounds.top + 4.0f}, crimson::Point{gx, scopeBounds.bottom - 4.0f}, {scopeGridBrush, 1.0f});
        }
    }
    canvas.Rect(scopeBounds, borderBrush, 4.0f, 1.2f);

    // 绘制示波器波形（正弦波 / 方波 / 三角波 / 频谱柱状图）
    // Draw oscilloscope waveform (Sine / Square / Triangle / Spectrum bars)
    const float centerY = (scopeBounds.top + scopeBounds.bottom) * 0.5f;
    const float maxAmp = (scopeBounds.bottom - scopeBounds.top) * 0.38f * g_custom_page_amplitude;
    const ULONGLONG tick = GetTickCount64();
    const float timeSec = static_cast<float>(tick) * 0.003f;

    if (g_custom_page_mode == 3) {
        // 模式 3：32 条动态频段柱状图
        // Mode 3: 32 dynamic frequency spectrum bars
        const int numBars = 32;
        const float scopeInnerW = (scopeBounds.right - scopeBounds.left) - 40.0f;
        const float barW = (scopeInnerW / static_cast<float>(numBars)) * 0.70f;
        const float barGap = (scopeInnerW / static_cast<float>(numBars)) * 0.30f;
        const float startBarX = scopeBounds.left + 20.0f;
        const float baseBarY = scopeBounds.bottom - 24.0f;
        const float totalBarH = (scopeBounds.bottom - scopeBounds.top) - 80.0f;

        for (int i = 0; i < numBars; ++i) {
            const float p = static_cast<float>(i) * 0.28f + timeSec * (g_custom_page_freq / 200.0f);
            const float hNorm = 0.15f + 0.80f * (0.5f + 0.5f * std::sin(p));
            const float bh = totalBarH * hNorm * g_custom_page_amplitude;
            const float bx = startBarX + static_cast<float>(i) * (barW + barGap);
            const SampleBounds bRect = SampleBounds{bx, baseBarY - bh, bx + barW, baseBarY};
            canvas.Rect(bRect, waveBrush);
        }
    } else {
        // 模式 0/1/2：连续矢量波形曲线
        // Mode 0/1/2: continuous vector waveform curve
        const int steps = 160;
        const float stepW = ((scopeBounds.right - scopeBounds.left) - 40.0f) / static_cast<float>(steps);
        const float startX = scopeBounds.left + 20.0f;
        const float freqScale = (g_custom_page_freq / 440.0f) * 0.04f;

        crimson::Point prevPt{};
        for (int i = 0; i <= steps; ++i) {
            const float x = startX + static_cast<float>(i) * stepW;
            const float phase = static_cast<float>(i) * freqScale * 6.2831853f + timeSec * 5.0f;
            float val = 0.0f;
            if (g_custom_page_mode == 0) {
                // 正弦波
                // Sine wave
                val = std::sin(phase);
            } else if (g_custom_page_mode == 1) {
                // 方波
                // Square wave
                val = (std::sin(phase) >= 0.0f ? 1.0f : -1.0f);
            } else {
                // 三角波
                // Triangle wave
                val = (std::asin(std::sin(phase)) / 1.5707963f);
            }
            const float y = centerY - val * maxAmp;
            const crimson::Point currPt = crimson::Point{x, y};
            if (i > 0) {
                canvas.batch.Line(prevPt, currPt, {waveBrush, 2.2f});
            }
            prevPt = currPt;
        }
    }

    // 绘制示波器 HUD 状态指示
    // Draw oscilloscope HUD status indicators
    {
        {
            const wchar_t* modeNames[] = { L"SINE WAVE", L"SQUARE WAVE", L"TRIANGLE WAVE", L"SPECTRUM FFT" };
            wchar_t hudTopLeft[128]{};
            swprintf_s(hudTopLeft, L"[MODE: %s] [FREQ: %.1f Hz] [AMP: %.0f%%]",
                       modeNames[g_custom_page_mode % 4], g_custom_page_freq, g_custom_page_amplitude * 100.0f);
            canvas.Label(hudTopLeft, SampleBounds{scopeBounds.left + 16.0f, scopeBounds.top + 10.0f, scopeBounds.right - 16.0f, scopeBounds.top + 28.0f}, goldBrush, 12);

            wchar_t hudBottom[128]{};
            swprintf_s(hudBottom, L"[DRAW COMMANDS] [FRAMES: %d] [INPUTS: %d]",
                       g_custom_page_render_count, g_custom_page_input_count);
            canvas.Label(hudBottom, SampleBounds{scopeBounds.left + 16.0f, scopeBounds.bottom - 24.0f, scopeBounds.right - 16.0f, scopeBounds.bottom - 6.0f}, dimTextBrush, 12);
        }
    }

    // 4. 绘制右侧控制面板与交互按钮
    // 4. Draw right control panel and interactive buttons
    canvas.Rect(panelBounds, bgPanelBrush, 4.0f);
    canvas.Rect(panelBounds, borderBrush, 4.0f, 1.2f);

    {
        {
            const wchar_t* pTitle = L"波形参数与交互控制 & Controls";
            canvas.Label(pTitle, SampleBounds{panelBounds.left + 16.0f, panelBounds.top + 16.0f, panelBounds.right - 16.0f, panelBounds.top + 38.0f}, goldBrush, 16);
        }

        // 显示当前参数指示卡片
        // Display current parameters indicator card
        const SampleBounds infoCard = SampleBounds{panelBounds.left + 16.0f, panelBounds.top + 46.0f, panelBounds.right - 16.0f, panelBounds.top + 130.0f};
        canvas.Rect(infoCard, btnBgNormal, 3.0f);
        canvas.Rect(infoCard, btnBorderNormal, 3.0f, 1.0f);

        {
            const wchar_t* modeNamesZh[] = { L"正弦波 (Sine)", L"方波 (Square)", L"三角波 (Triangle)", L"音频动态频谱 (Spectrum)" };
            wchar_t cardText[256]{};
            swprintf_s(cardText, L"当前波形模式: %s\n基础振荡频率: %.1f Hz  (步进 ±50 Hz)\n交互支持: 键盘方向键 & 确认 & 滚轮调频 & 鼠标点击",
                       modeNamesZh[g_custom_page_mode % 4], g_custom_page_freq);
            canvas.Label(cardText, SampleBounds{infoCard.left + 12.0f, infoCard.top + 8.0f, infoCard.right - 12.0f, infoCard.bottom - 8.0f}, textBrush, 13);
        }
    }

    // 绘制 7 个控制按钮并缓存布局供输入命中测试
    // Draw 7 control buttons and cache layout for input hit-testing
    g_custom_page_btn_layout = ComputeCustomPageButtons(panelBounds.left, panelBounds.top, panelBounds.right - panelBounds.left);
    const wchar_t* btnLabels[7] = {
        L"正弦波 & Sine",
        L"方波 & Square",
        L"三角波 & Triangle",
        L"动态频谱 & Spectrum",
        L"降低频率 (-50Hz)",
        L"增加频率 (+50Hz)",
        L"返回设置菜单 & Return (Esc)"
    };

    for (int i = 0; i < 7; ++i) {
        const SampleBounds bRect = g_custom_page_btn_layout.rects[i];
        const bool isFocused = (g_custom_page_focused_btn == i);
        const bool isSelectedMode = (i < 4 && g_custom_page_mode == i);

        const auto bBg = (isFocused || isSelectedMode) ? btnBgFocus : btnBgNormal;
        const auto bBorder = isFocused ? btnBorderFocus : (isSelectedMode ? borderBrush : btnBorderNormal);
        const auto bText = isFocused ? goldBrush : (isSelectedMode ? goldBrush : textBrush);

        canvas.Rect(bRect, bBg, 3.0f);
        canvas.Rect(bRect, bBorder, 3.0f, isFocused ? 1.6f : 1.0f);
        {
            canvas.Label(btnLabels[i], bRect, bText, 13, 1);
        }
    }

    // 5. 底部提示栏
    // 5. Bottom tip bar
    {
        {
            const wchar_t* tipStr = L"[Esc & B] 返回设置  [↑ ↓ ← →] 选择控制项  [Enter & A] 确认触发  [鼠标滚轮] 调节频率  [左键点击] 切换与返回";
            canvas.Label(tipStr, SampleBounds{pageBounds.left + 20.0f, pageBounds.bottom - 36.0f, pageBounds.right - 20.0f, pageBounds.bottom - 12.0f}, dimTextBrush, 12);
        }
    }
    g_client.Submit(canvas.batch);

    // 路径命令演示画在示波器左下角，验证三个入口共享同一份实例列表。
    // The path demo sits in the scope's lower-left corner and confirms all three entry points share one
    // instance list.
    DrawSamplePathDemo(scopeBounds, goldBrush, waveBrush);
}

// 第三层自绘页面输入分发回调：全面支持键盘、手柄导航、鼠标移动/悬停、点击激活与滚轮调频
// Third-level custom page input dispatch callback: full support for keyboard, gamepad nav, mouse move/hover, click activation & wheel frequency tuning
int SampleCustomPageInput(const char*, const CrimsonCustomInputEvent* event, void*) {
    ++g_custom_page_input_count;
    if (!event) return 1;

    // 若尚未完成首次渲染，使用默认虚拟面板几何布局
    // If first render hasn't occurred yet, use default virtual panel layout
    CustomPageButtonLayout layout = g_custom_page_btn_layout;
    if (layout.rects[0].right <= layout.rects[0].left) {
        layout = ComputeCustomPageButtons(1194.0f, 244.0f, 540.0f);
    }

    // 执行指定索引按钮的对应动作
    // Execute the action corresponding to the button at given index
    auto executeBtn = [&](int idx) {
        // 自绘页面显式使用可选音效 API；不可用时仍执行操作，所有权由宿主管理。
        // Custom pages explicitly use the optional audio API; actions still work when unavailable and the host owns playback.
        if (idx >= 0 && idx <= 6) g_client.PlaySound(idx == 6 ? CRIMSON_SOUND_CANCEL : CRIMSON_SOUND_DEFAULT);
        if (idx >= 0 && idx <= 3) {
            // 切换波形模式
            // Switch waveform mode
            g_custom_page_mode = idx;
        } else if (idx == 4) {
            // 降低频率（最低 50Hz）
            // Decrease frequency (min 50Hz)
            g_custom_page_freq = std::max(50.0f, g_custom_page_freq - 50.0f);
        } else if (idx == 5) {
            // 增加频率（最高 2000Hz）
            // Increase frequency (max 2000Hz)
            g_custom_page_freq = std::min(2000.0f, g_custom_page_freq + 50.0f);
        } else if (idx == 6) {
            // 返回并关闭第三层自绘页面
            // Return and close the third-level custom page
            g_mod.ClosePage();
        }
    };

    // 1. 归一化导航动作处理（键盘方向键、Enter、Esc 及手柄摇杆/Dpad/按键）
    // 1. Normalized navigation action handling (keyboard arrows, Enter, Esc, and gamepad stick/dpad/buttons)
    if (event->kind == CRIMSON_INPUT_ACTION) {
        if (event->action == CRIMSON_NAV_BACK) {
            g_client.PlaySound(CRIMSON_SOUND_CANCEL);
            g_mod.ClosePage();
            return 1;
        }
        if (event->action == CRIMSON_NAV_UP) {
            g_client.PlaySound(CRIMSON_SOUND_NAVIGATE);
            g_custom_page_focused_btn = (g_custom_page_focused_btn + 7 - 1) % 7;
            return 1;
        }
        if (event->action == CRIMSON_NAV_DOWN) {
            g_client.PlaySound(CRIMSON_SOUND_NAVIGATE);
            g_custom_page_focused_btn = (g_custom_page_focused_btn + 1) % 7;
            return 1;
        }
        if (event->action == CRIMSON_NAV_LEFT) {
            if (g_custom_page_focused_btn == 4 || g_custom_page_focused_btn == 5) {
                g_custom_page_freq = std::max(50.0f, g_custom_page_freq - 50.0f);
            } else {
                g_custom_page_focused_btn = (g_custom_page_focused_btn + 7 - 1) % 7;
            }
            return 1;
        }
        if (event->action == CRIMSON_NAV_RIGHT) {
            if (g_custom_page_focused_btn == 4 || g_custom_page_focused_btn == 5) {
                g_custom_page_freq = std::min(2000.0f, g_custom_page_freq + 50.0f);
            } else {
                g_custom_page_focused_btn = (g_custom_page_focused_btn + 1) % 7;
            }
            return 1;
        }
        if (event->action == CRIMSON_NAV_ACTIVATE) {
            executeBtn(g_custom_page_focused_btn);
            return 1;
        }
    }

    // 2. 鼠标移动与悬停高亮
    // 2. Mouse movement and hover highlight
    if (event->kind == CRIMSON_INPUT_MOUSE_MOVE) {
        g_custom_page_mouse_x = event->mouse_x;
        g_custom_page_mouse_y = event->mouse_y;
        for (int i = 0; i < 7; ++i) {
            const auto& r = layout.rects[i];
            if (event->mouse_x >= r.left && event->mouse_x <= r.right &&
                event->mouse_y >= r.top && event->mouse_y <= r.bottom) {
                g_custom_page_focused_btn = i;
                break;
            }
        }
        return 1;
    }

    // 3. 鼠标左键点击命中测试
    // 3. Mouse left button click hit-test
    if (event->kind == CRIMSON_INPUT_MOUSE_DOWN) {
        for (int i = 0; i < 7; ++i) {
            const auto& r = layout.rects[i];
            if (event->mouse_x >= r.left && event->mouse_x <= r.right &&
                event->mouse_y >= r.top && event->mouse_y <= r.bottom) {
                g_custom_page_focused_btn = i;
                executeBtn(i);
                return 1;
            }
        }
        return 1;
    }

    // 4. 鼠标滚轮调节振荡频率
    // 4. Mouse wheel frequency adjustment
    if (event->kind == CRIMSON_INPUT_MOUSE_WHEEL) {
        const float delta = event->wheel_delta > 0.0f ? 50.0f : -50.0f;
        g_custom_page_freq = std::clamp(g_custom_page_freq + delta, 50.0f, 2000.0f);
        return 1;
    }

    return 0;
}

// 自绘行焦点进入回调
// Custom row focus enter callback
void SampleCustomRowEnter(const char*, const char*, void*) {
    ++g_custom_row_enter_count;
}

// 自绘行焦点离开回调
// Custom row focus exit callback
void SampleCustomRowExit(const char*, const char*, void*) {
    ++g_custom_row_exit_count;
}

// 动态 3D 预览状态：全画幅 960x540 主场景 + 两路 256x256 实时纹理流（同时压测三路 update_image）
// Dynamic 3D preview state: full-frame 960x540 main scene + two 256x256 live streams (3x update_image)
struct Dynamic3DPreviewState {
    static constexpr uint32_t kWidth = 960;
    static constexpr uint32_t kHeight = 540;
    static constexpr uint32_t kPipSize = 256;
    crimson::ResidentImage image;
    crimson::ResidentImage pipPlasma;
    crimson::ResidentImage pipTunnel;
    std::vector<uint8_t> pixels;
    std::vector<uint8_t> pipPlasmaPixels;
    std::vector<uint8_t> pipTunnelPixels;
    uint64_t frameCount = 0;
    ULONGLONG lastFpsTick = 0;
    uint32_t fpsFrames = 0;
    float currentFps = 0.0f;

    // 渲染透视棋盘格地面、多立方体 3D 场景与飞行星点到预乘 BGRA8 缓冲
    // Render perspective grid floor, multi-cube 3D scene, and flying starfield into premultiplied BGRA8
    void RenderFrame(float t) {
        const size_t byteCount = size_t(kWidth) * kHeight * 4u;
        if (pixels.size() != byteCount) pixels.resize(byteCount);

        // 1. 天空渐变 + 透视 3D 网格地面
        // 1. Sky gradient + perspective 3D grid floor
        const uint32_t horizon = kHeight * 44u / 100u;
        for (uint32_t y = 0; y < kHeight; ++y) {
            uint8_t* row = pixels.data() + size_t(y) * kWidth * 4u;
            if (y <= horizon) {
                const float fy = float(y) / float(horizon);
                const uint8_t b = static_cast<uint8_t>(38 + 26 * fy);
                const uint8_t g = static_cast<uint8_t>(16 + 18 * fy);
                const uint8_t r = static_cast<uint8_t>(22 + 28 * fy * fy);
                for (uint32_t x = 0; x < kWidth; ++x) {
                    row[x * 4 + 0] = b;
                    row[x * 4 + 1] = g;
                    row[x * 4 + 2] = r;
                    row[x * 4 + 3] = 255;
                }
            } else {
                const float dy = float(y - horizon) / float(kHeight - horizon);
                const float depth = 1.6f / (dy + 0.04f);
                const float zWorld = depth + t * 3.5f;
                const float fog = std::clamp(dy * 1.4f, 0.12f, 1.0f);
                const int gz = static_cast<int>(std::floor(zWorld));
                const float fz = zWorld - float(gz);
                const bool lineZ = fz < 0.07f;
                for (uint32_t x = 0; x < kWidth; ++x) {
                    const float nx = (float(x) - kWidth * 0.5f) / (kWidth * 0.5f);
                    const float xWorld = nx * depth * 1.45f;
                    const int gx = static_cast<int>(std::floor(xWorld));
                    const float fx = xWorld - float(gx);
                    const bool lineX = fx < 0.07f;
                    const bool checker = ((gx + gz) & 1) != 0;
                    uint8_t r = checker ? 34 : 20;
                    uint8_t g = checker ? 28 : 17;
                    uint8_t b = checker ? 26 : 18;
                    if (lineX || lineZ) {
                        r = 210; g = 148; b = 78;
                    }
                    row[x * 4 + 0] = static_cast<uint8_t>(b * fog + 28 * (1.0f - fog));
                    row[x * 4 + 1] = static_cast<uint8_t>(g * fog + 18 * (1.0f - fog));
                    row[x * 4 + 2] = static_cast<uint8_t>(r * fog + 22 * (1.0f - fog));
                    row[x * 4 + 3] = 255;
                }
            }
        }

        // 2. 3D 飞行粒子（星点）
        // 2. 3D flying starfield particles
        for (int s = 0; s < 48; ++s) {
            const float seed = float(s) * 1.73205f;
            const float pz = 0.8f + std::fmod(seed * 3.1f + (20.0f - std::fmod(t * 4.5f + seed * 2.0f, 19.2f)), 19.2f);
            const float px = std::sin(seed * 5.7f) * 4.2f;
            const float py = std::cos(seed * 3.9f) * 2.0f + 0.6f;
            const float invZ = 420.0f / pz;
            const int sx = static_cast<int>(kWidth * 0.5f + px * invZ);
            const int sy = static_cast<int>(kHeight * 0.44f - py * invZ);
            const int rad = pz < 5.0f ? 2 : 1;
            if (sx >= rad && sx + rad < int(kWidth) && sy >= rad && sy + rad < int(kHeight)) {
                const uint8_t bright = static_cast<uint8_t>(std::clamp(255.0f - pz * 10.0f, 90.0f, 255.0f));
                for (int oy = -rad; oy <= rad; ++oy) {
                    uint8_t* row = pixels.data() + size_t(sy + oy) * kWidth * 4u;
                    for (int ox = -rad; ox <= rad; ++ox) {
                        row[(sx + ox) * 4 + 0] = bright;
                        row[(sx + ox) * 4 + 1] = bright;
                        row[(sx + ox) * 4 + 2] = 255;
                    }
                }
            }
        }

        // 3. 多立方体 3D 渲染（中心主立方体 + 3 个公转卫星立方体）
        // 3. Multi-cube 3D rendering (central hero cube + 3 orbiting satellite cubes)
        struct Vec3 { float x, y, z; };
        struct TriJob {
            float x0, y0, x1, y1, x2, y2;
            float depth;
            uint8_t r, g, b;
        };
        std::vector<TriJob> triJobs;
        triJobs.reserve(48);

        const auto emitCube = [&](Vec3 center, float scale, float ay, float ax, uint8_t baseR, uint8_t baseG, uint8_t baseB) {
            static constexpr Vec3 kVerts[8] = {
                {-1, -1, -1}, { 1, -1, -1}, { 1,  1, -1}, {-1,  1, -1},
                {-1, -1,  1}, { 1, -1,  1}, { 1,  1,  1}, {-1,  1,  1}
            };
            static constexpr int kFaces[6][4] = {
                {0, 1, 2, 3}, {5, 4, 7, 6}, {4, 0, 3, 7},
                {1, 5, 6, 2}, {3, 2, 6, 7}, {4, 5, 1, 0}
            };
            const float cy = std::cos(ay), sy = std::sin(ay);
            const float cx = std::cos(ax), sx = std::sin(ax);
            Vec3 world[8]{};
            float sx2d[8]{}, sy2d[8]{};
            const float fov = 500.0f;
            for (int i = 0; i < 8; ++i) {
                const float vx = kVerts[i].x * scale;
                const float vy = kVerts[i].y * scale;
                const float vz = kVerts[i].z * scale;
                const float x1 = vx * cy + vz * sy;
                const float z1 = -vx * sy + vz * cy;
                const float y2 = vy * cx - z1 * sx;
                const float z2 = vy * sx + z1 * cx;
                world[i] = {x1 + center.x, y2 + center.y, z2 + center.z};
                if (world[i].z <= 0.25f) return;
                const float invZ = fov / world[i].z;
                sx2d[i] = kWidth * 0.5f + world[i].x * invZ;
                sy2d[i] = kHeight * 0.46f - world[i].y * invZ;
            }
            for (int f = 0; f < 6; ++f) {
                const int* idx = kFaces[f];
                const Vec3& v0 = world[idx[0]];
                const Vec3& v1 = world[idx[1]];
                const Vec3& v2 = world[idx[2]];
                const Vec3 e1{v1.x - v0.x, v1.y - v0.y, v1.z - v0.z};
                const Vec3 e2{v2.x - v0.x, v2.y - v0.y, v2.z - v0.z};
                const Vec3 n{e1.y * e2.z - e1.z * e2.y, e1.z * e2.x - e1.x * e2.z, e1.x * e2.y - e1.y * e2.x};
                if (n.x * (-v0.x) + n.y * (-v0.y) + n.z * (-v0.z) <= 0.0f) continue;
                const float nLen = std::sqrt(n.x * n.x + n.y * n.y + n.z * n.z);
                const float light = nLen > 1e-5f
                    ? std::clamp(0.42f + 0.58f * ((-n.x * 0.35f + n.y * 0.72f - n.z * 0.59f) / nLen), 0.28f, 1.0f)
                    : 0.6f;
                const float depth = (world[idx[0]].z + world[idx[1]].z + world[idx[2]].z + world[idx[3]].z) * 0.25f;
                const uint8_t cr = static_cast<uint8_t>(std::min(255.0f, baseR * light));
                const uint8_t cg = static_cast<uint8_t>(std::min(255.0f, baseG * light));
                const uint8_t cb = static_cast<uint8_t>(std::min(255.0f, baseB * light));
                triJobs.push_back({sx2d[idx[0]], sy2d[idx[0]], sx2d[idx[1]], sy2d[idx[1]], sx2d[idx[2]], sy2d[idx[2]], depth, cr, cg, cb});
                triJobs.push_back({sx2d[idx[0]], sy2d[idx[0]], sx2d[idx[2]], sy2d[idx[2]], sx2d[idx[3]], sy2d[idx[3]], depth, cr, cg, cb});
            }
        };

        emitCube({0.0f, 0.15f + 0.18f * std::sin(t * 2.0f), 4.6f}, 1.05f, t * 1.15f, t * 0.72f, 245, 198, 128);
        for (int s = 0; s < 3; ++s) {
            const float orbit = t * 1.6f + float(s) * 2.094395f;
            const Vec3 pos{std::cos(orbit) * 2.25f, 0.25f + 0.35f * std::sin(orbit * 1.5f), 4.6f + std::sin(orbit) * 1.45f};
            const uint8_t cols[3][3] = {{220, 96, 84}, {96, 196, 232}, {150, 224, 126}};
            emitCube(pos, 0.42f, t * 2.1f + s, t * 1.3f - s, cols[s][0], cols[s][1], cols[s][2]);
        }

        std::sort(triJobs.begin(), triJobs.end(), [](const TriJob& a, const TriJob& b) { return a.depth > b.depth; });
        for (const auto& tri : triJobs) {
            const int minX = std::max(0, static_cast<int>(std::floor(std::min({tri.x0, tri.x1, tri.x2}))));
            const int maxX = std::min(int(kWidth) - 1, static_cast<int>(std::ceil(std::max({tri.x0, tri.x1, tri.x2}))));
            const int minY = std::max(0, static_cast<int>(std::floor(std::min({tri.y0, tri.y1, tri.y2}))));
            const int maxY = std::min(int(kHeight) - 1, static_cast<int>(std::ceil(std::max({tri.y0, tri.y1, tri.y2}))));
            const float area = (tri.x1 - tri.x0) * (tri.y2 - tri.y0) - (tri.x2 - tri.x0) * (tri.y1 - tri.y0);
            if (std::fabs(area) < 1e-3f) continue;
            const float invArea = 1.0f / area;
            for (int py = minY; py <= maxY; ++py) {
                uint8_t* row = pixels.data() + size_t(py) * kWidth * 4u;
                for (int px = minX; px <= maxX; ++px) {
                    const float cxp = px + 0.5f, cyp = py + 0.5f;
                    const float w0 = ((tri.x1 - cxp) * (tri.y2 - cyp) - (tri.x2 - cxp) * (tri.y1 - cyp)) * invArea;
                    const float w1 = ((tri.x2 - cxp) * (tri.y0 - cyp) - (tri.x0 - cxp) * (tri.y2 - cyp)) * invArea;
                    const float w2 = 1.0f - w0 - w1;
                    if (w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) {
                        row[px * 4 + 0] = tri.b;
                        row[px * 4 + 1] = tri.g;
                        row[px * 4 + 2] = tri.r;
                        row[px * 4 + 3] = 255;
                    }
                }
            }
        }

        // 4. 渲染两路 256x256 画中画流式纹理（等离子波纹 + 同心隧道波）
        // 4. Render two 256x256 PIP streaming textures (plasma wave + radial tunnel wave)
        const size_t pipBytes = size_t(kPipSize) * kPipSize * 4u;
        if (pipPlasmaPixels.size() != pipBytes) pipPlasmaPixels.resize(pipBytes);
        if (pipTunnelPixels.size() != pipBytes) pipTunnelPixels.resize(pipBytes);
        for (uint32_t y = 0; y < kPipSize; ++y) {
            uint8_t* pRow = pipPlasmaPixels.data() + size_t(y) * kPipSize * 4u;
            uint8_t* tRow = pipTunnelPixels.data() + size_t(y) * kPipSize * 4u;
            const float fy = (float(y) - 128.0f) / 128.0f;
            for (uint32_t x = 0; x < kPipSize; ++x) {
                const float fx = (float(x) - 128.0f) / 128.0f;
                const float v1 = std::sin(fx * 5.0f + t * 2.5f) + std::cos(fy * 5.0f - t * 1.9f);
                const float pNorm = 0.5f + 0.25f * v1;
                pRow[x * 4 + 0] = static_cast<uint8_t>(60 + 180 * (1.0f - pNorm));
                pRow[x * 4 + 1] = static_cast<uint8_t>(40 + 140 * pNorm);
                pRow[x * 4 + 2] = static_cast<uint8_t>(120 + 135 * pNorm);
                pRow[x * 4 + 3] = 255;

                const float dist = std::sqrt(fx * fx + fy * fy);
                const float ring = 0.5f + 0.5f * std::sin(dist * 18.0f - t * 6.0f);
                tRow[x * 4 + 0] = static_cast<uint8_t>(80 + 170 * ring);
                tRow[x * 4 + 1] = static_cast<uint8_t>(140 + 115 * ring);
                tRow[x * 4 + 2] = static_cast<uint8_t>(50 + 160 * (1.0f - ring));
                tRow[x * 4 + 3] = 255;
            }
        }

        ++frameCount;
        ++fpsFrames;
        const ULONGLONG now = GetTickCount64();
        if (lastFpsTick == 0) lastFpsTick = now;
        if (now - lastFpsTick >= 500ull) {
            currentFps = float(fpsFrames) * 1000.0f / float(now - lastFpsTick);
            fpsFrames = 0;
            lastFpsTick = now;
        }
    }
};

Dynamic3DPreviewState g_dynamic_3d_preview;

// 自绘行绘制回调：使用绘制命令实时绘制动态音频频谱与原生风格操作按钮
// Custom row render callback: draws dynamic audio spectrum and native-style action button via SDK commands
void SampleCustomRowRender(const char*, const char* item_key, const CrimsonCustomRenderContext* ctx, void*) {
    ++g_custom_row_render_count;
    if (!ctx) return;
    SampleCanvas canvas;

    if (item_key && std::strcmp(item_key, "General.DynamicImagePreview") == 0) {
        const SampleBounds bounds{ctx->left, ctx->top, ctx->right, ctx->bottom};
        const float t = static_cast<float>(GetTickCount64() % 600000ull) * 0.001f;
        g_dynamic_3d_preview.RenderFrame(t);

        const uint32_t mainStride = Dynamic3DPreviewState::kWidth * 4u;
        const uint32_t mainBytes = mainStride * Dynamic3DPreviewState::kHeight;
        const uint32_t pipStride = Dynamic3DPreviewState::kPipSize * 4u;
        const uint32_t pipBytes = pipStride * Dynamic3DPreviewState::kPipSize;

        const auto ensureAndUpdate = [](crimson::ResidentImage& img, const std::vector<uint8_t>& buf,
                                        uint32_t w, uint32_t h, uint32_t stride, uint32_t bytes) -> bool {
            if (!img.Valid()) {
                img = g_client.CreateImage(buf.data(), w, h, stride, bytes);
                return img.Valid();
            }
            return img.Update(buf.data(), w, h, stride, bytes);
        };

        const bool okMain = ensureAndUpdate(g_dynamic_3d_preview.image, g_dynamic_3d_preview.pixels,
                                            Dynamic3DPreviewState::kWidth, Dynamic3DPreviewState::kHeight,
                                            mainStride, mainBytes);
        const bool okP1 = ensureAndUpdate(g_dynamic_3d_preview.pipPlasma, g_dynamic_3d_preview.pipPlasmaPixels,
                                          Dynamic3DPreviewState::kPipSize, Dynamic3DPreviewState::kPipSize,
                                          pipStride, pipBytes);
        const bool okP2 = ensureAndUpdate(g_dynamic_3d_preview.pipTunnel, g_dynamic_3d_preview.pipTunnelPixels,
                                          Dynamic3DPreviewState::kPipSize, Dynamic3DPreviewState::kPipSize,
                                          pipStride, pipBytes);

        // 全画幅铺满整个自绘行区域
        // Fill the entire custom row area with the 3D scene
        const crimson::Point fullTL{bounds.left + 4.0f, bounds.top + 4.0f};
        const crimson::Point fullBR{bounds.right - 4.0f, bounds.bottom - 4.0f};
        if (g_dynamic_3d_preview.image.Valid()) {
            canvas.batch.Image(fullTL, fullBR, g_dynamic_3d_preview.image,
                               crimson::Point{0.0f, 0.0f},
                               crimson::Point{float(Dynamic3DPreviewState::kWidth), float(Dynamic3DPreviewState::kHeight)});
        }

        // 右上角与右下角叠加两路 256x256 画中画流式纹理
        // Overlay two 256x256 PIP streaming textures on the right
        const float pipDraw = 112.0f;
        const float pipX = fullBR.x - pipDraw - 10.0f;
        if (g_dynamic_3d_preview.pipPlasma.Valid()) {
            canvas.batch.Image(crimson::Point{pipX, fullTL.y + 10.0f},
                               crimson::Point{pipX + pipDraw, fullTL.y + 10.0f + pipDraw},
                               g_dynamic_3d_preview.pipPlasma,
                               crimson::Point{0.0f, 0.0f},
                               crimson::Point{float(Dynamic3DPreviewState::kPipSize), float(Dynamic3DPreviewState::kPipSize)});
        }
        if (g_dynamic_3d_preview.pipTunnel.Valid()) {
            canvas.batch.Image(crimson::Point{pipX, fullBR.y - pipDraw - 10.0f},
                               crimson::Point{pipX + pipDraw, fullBR.y - 10.0f},
                               g_dynamic_3d_preview.pipTunnel,
                               crimson::Point{0.0f, 0.0f},
                               crimson::Point{float(Dynamic3DPreviewState::kPipSize), float(Dynamic3DPreviewState::kPipSize)});
        }

        // 叠加半透明信息条与边框
        // Overlay translucent telemetry HUD and border
        canvas.Rect(SampleBounds{fullTL.x + 10.0f, fullTL.y + 10.0f, fullTL.x + 390.0f, fullTL.y + 84.0f},
                    CrimsonColorRGBA{14, 14, 18, 185}, 4.0f);
        canvas.Rect(bounds, ctx->focused ? CrimsonColorRGBA{249, 213, 152, 242} : CrimsonColorRGBA{60, 54, 48, 179},
                    3.0f, ctx->focused ? 2.0f : 1.0f);

        wchar_t infoBuf[200]{};
        swprintf_s(infoBuf,
                   L"全画幅 3D + 3路流式 update_image (%s)\n主场景 960x540 + 2x 256x256 (2.48 MiB)\n帧数 Frame: %llu | %.1f FPS",
                   (okMain && okP1 && okP2) ? L"OK" : L"FAIL",
                   static_cast<unsigned long long>(g_dynamic_3d_preview.frameCount),
                   g_dynamic_3d_preview.currentFps);
        canvas.Label(infoBuf,
                     SampleBounds{fullTL.x + 20.0f, fullTL.y + 16.0f, fullTL.x + 382.0f, fullTL.y + 78.0f},
                     CrimsonColorRGBA{246, 240, 240, 245}, 14);
        g_client.Submit(canvas.batch);
        return;
    }

    // 绘制自绘区域半透明底板与聚焦外框
    // Draw custom area semi-transparent background and focus frame
    const SampleBounds bounds = SampleBounds{ctx->left, ctx->top, ctx->right, ctx->bottom};

    const auto bgBrush = CrimsonColorRGBA{24,22,21,217};
    const auto borderBrush = ctx->focused ? CrimsonColorRGBA{249,213,152,242}
                                           : CrimsonColorRGBA{60,54,48,179};
    const auto barBrush = CrimsonColorRGBA{249,213,152,230};
    const auto textBrush = CrimsonColorRGBA{246,240,240,242};
    const auto btnBgBrush = CrimsonColorRGBA{35,32,29,230};
    const auto btnBorderBrush = CrimsonColorRGBA{203,168,114,230};

    {
        canvas.Rect(bounds, bgBrush, 3.0f);
    }
    {
        canvas.Rect(bounds, borderBrush, 3.0f, ctx->focused ? 1.5f : 1.0f);
    }

    // 绘制标题与模式指示文本
    // Draw title and mode indicator text
    {
        {
            const wchar_t* modeNames[] = { L"正弦波 & Sine", L"方波 & Square", L"三角波 & Triangle", L"动态频谱 & Spectrum" };
            wchar_t titleBuf[128]{};
            swprintf_s(titleBuf, L"自绘波形条目 [%s | %.0f Hz]", modeNames[g_custom_page_mode % 4], g_custom_page_freq);
            canvas.Label(titleBuf, SampleBounds{bounds.left + 20.0f, bounds.top + 8.0f, bounds.right - 260.0f, bounds.top + 28.0f}, textBrush, 14);
        }
    }

    // 绘制动态频谱或波形图元
    // Draw dynamic spectrum bars or waveform primitives
    {
        const float barStartY = bounds.top + 34.0f;
        const float barMaxH = std::max(10.0f, (bounds.bottom - bounds.top) - 44.0f);
        const float startX = bounds.left + 20.0f;
        const float availW = std::max(50.0f, (bounds.right - bounds.left) - 280.0f);
        const float barW = 6.0f;
        const float barGap = 4.0f;
        const int numBars = std::clamp(static_cast<int>(availW / (barW + barGap)), 6, 40);
        const ULONGLONG tick = GetTickCount64();

        for (int i = 0; i < numBars; ++i) {
            float hNorm = 0.5f;
            if (g_custom_page_mode == 0) {
                // 正弦波
                // Sine wave
                hNorm = 0.5f + 0.45f * std::sin(static_cast<float>(i) * 0.4f + static_cast<float>(tick) * 0.005f);
            } else if (g_custom_page_mode == 1) {
                // 方波
                // Square wave
                const float s = std::sin(static_cast<float>(i) * 0.4f + static_cast<float>(tick) * 0.005f);
                hNorm = s >= 0 ? 0.90f : 0.15f;
            } else if (g_custom_page_mode == 2) {
                // 三角波
                // Triangle wave
                const float s = std::sin(static_cast<float>(i) * 0.4f + static_cast<float>(tick) * 0.005f);
                hNorm = 0.5f + 0.45f * (std::asin(s) / 1.5707963f);
            } else {
                // 动态频谱
                // Dynamic spectrum
                const float phase = static_cast<float>(i) * 0.35f + static_cast<float>(tick) * 0.005f;
                hNorm = 0.20f + 0.75f * (0.5f + 0.5f * std::sin(phase));
            }
            const float bh = barMaxH * std::clamp(hNorm, 0.08f, 1.0f);
            const float bx = startX + static_cast<float>(i) * (barW + barGap);
            const SampleBounds barRect = SampleBounds(bx, barStartY + (barMaxH - bh), bx + barW, barStartY + barMaxH);
            canvas.Rect(barRect, barBrush);
        }
    }

    // 在右侧绘制原生风格操作按钮：打开三级自绘页面
    // Draw native-style action button on the right side: open third-level custom page
    const SampleBounds btnRect = SampleBounds{bounds.right - 230.0f, bounds.top + 16.0f, bounds.right - 20.0f, bounds.bottom - 16.0f};
    {
        canvas.Rect(btnRect, btnBgBrush, 3.0f);
        canvas.Rect(btnRect, btnBorderBrush, 3.0f, 1.2f);
    }
    {
        {
            const wchar_t* btnLabel = L"打开三级页面 [点击 & Enter]";
            canvas.Label(btnLabel, btnRect, textBrush, 13, 1);
        }
    }
    g_client.Submit(canvas.batch);
}

// 自绘行输入分发回调：全面支持键盘/手柄左右调频、确认切模与鼠标点击直达三级自绘页面
// Custom row input dispatch callback: full support for left/right freq adjustment, activate mode toggle & click to open 3rd page
int SampleCustomRowInput(const char*, const char*, const CrimsonCustomInputEvent* event, void*) {
    ++g_custom_row_input_count;
    if (!event) return 1;

    // 处理键盘与手柄归一化导航动作
    // Handle keyboard and gamepad normalized navigation actions
    if (event->kind == CRIMSON_INPUT_ACTION) {
        if (event->action == CRIMSON_NAV_LEFT) {
            // 向左：降低频率
            // Left: decrease frequency
            g_custom_page_freq = std::max(50.0f, g_custom_page_freq - 50.0f);
            return 1;
        }
        if (event->action == CRIMSON_NAV_RIGHT) {
            // 向右：增加频率
            // Right: increase frequency
            g_custom_page_freq = std::min(2000.0f, g_custom_page_freq + 50.0f);
            return 1;
        }
        if (event->action == CRIMSON_NAV_ACTIVATE) {
            // 确认键：轮换波形模式
            // Activate: cycle waveform mode
            g_custom_page_mode = (g_custom_page_mode + 1) % 4;
            return 1;
        }
    }

    // 处理鼠标点击事件：点击自绘行或其内置按钮打开第三层全屏页面
    // Handle mouse click event: click custom row or its embedded button to open third-level page
    if (event->kind == CRIMSON_INPUT_MOUSE_DOWN) {
        CrimsonModCustomPageCallbacks cbs{};
        cbs.on_enter = &SampleCustomPageEnter;
        cbs.on_render = &SampleCustomPageRender;
        cbs.on_input = &SampleCustomPageInput;
        cbs.on_exit = &SampleCustomPageExit;
        g_mod.OpenPage("sample_custom_page", cbs);
        return 1;
    }

    // 未处理的事件必须返回 0，避免吞掉宿主的导航/返回等动作
    // Unhandled events must return 0 so host navigation/back actions are never swallowed
    return 0;
}

// 游戏画面叠加层绘制回调：演示 SDK 图元绘制、游戏字体渲染与 HDR 颜色模式适配
// Game screen overlay render callback: demonstrates SDK commands primitive drawing, game font text and HDR color mode adaptation
void SampleOverlayRender(const char*, const CrimsonOverlayRenderContext* ctx, void*) {
    ++g_overlay_render_count;
    if (!ctx || !g_demo_enabled) return;
    // [GameCSS] itemlist.css:40 .list-item-hover-bg 沿用示例图层的底色和边框。
    // [GameCSS] itemlist.css:40 .list-item-hover-bg retains the sample layer backdrop and border.
    static thread_local crimson::DrawList card;
    card.Clear();
    card.Rect({50,50}, {440,215}, {{12,11,10,217}}, 4);
    card.Rect({50,50}, {440,215}, {{203,168,114,230},1.5f}, 4);
    card.Line({65,180}, {425,180}, {{203,168,114,230},2});
    // [GameCSS] cdcommon_font.css:12 底部渐隐带由双色渐变命令一次画完，不需要 Direct2D 画刷。
    // [GameCSS] cdcommon_font.css:12 the bottom fade band is one two-stop gradient command, with no Direct2D brush.
    card.Gradient({50,215}, {440,247}, {203,168,114,150}, {203,168,114,0}, true);
    // 椭圆与自定义多边形裁切演示：作用域结束后后续内容恢复完整绘制区域。
    // Ellipse and custom polygon clipping demo: later drawing restores the full area when each scope ends.
    {
        auto clip = card.ClipEllipse({66, 173}, {130, 211});
        card.Rect({58, 176}, {138, 209}, crimson::Paint{{72, 194, 235, 170}, 0.0f,
                  crimson::Blend::Screen}, 5.0f);
    }
    {
        const crimson::Point shape[] = {{148, 174}, {205, 174}, {221, 193}, {179, 211}, {148, 198}};
        auto clip = card.ClipPath(shape, std::size(shape));
        card.Bezier({148, 193}, {164, 171}, {194, 215}, {218, 188},
                    crimson::Paint{{115, 217, 115, 220}, 3.0f, crimson::Blend::Add}, 20);
    }
    // [GameCSS] cdcommon_font.css:19 .font-text-sub-white 使用宿主的游戏字体选择。仅显式选择系统字体时设置字体族。
    // [GameCSS] cdcommon_font.css:19 .font-text-sub-white follows the host game font policy. Supply a family only for an explicit system choice.
    const auto demoFont = GetDemoFont();
    const wchar_t* font = demoFont.family.empty() ? nullptr : demoFont.family.c_str();
    const CrimsonColorRGBA gold{237, 201, 125, 255}, white{242, 242, 242, 255};
    const CrimsonColorRGBA green{115, 217, 115, 255}, grey{180, 180, 180, 255};
    const CrimsonDrawTextParams heading{sizeof(CrimsonDrawTextParams), 18.f, &gold, 1, 0, 1, font};
    const CrimsonDrawTextParams mode{sizeof(CrimsonDrawTextParams), 15.f, &white, 1, 0, 1, font};
    const CrimsonDrawTextParams whitePoint{sizeof(CrimsonDrawTextParams), 14.f, &green, 1, 0, 1, font};
    const CrimsonDrawTextParams fontName{sizeof(CrimsonDrawTextParams), 13.f, &grey, 0, 0, 0, font};

    const char* hdrDesc = "Color space SDR sRGB";
    if (ctx->hdr_mode == 1) hdrDesc = "Color space HDR scRGB";
    else if (ctx->hdr_mode == 2) hdrDesc = "Color space HDR10 PQ";
    char nits[64]{};
    std::snprintf(nits, sizeof(nits), "Paper white %.0f nits & Style %d", ctx->paper_white_nits, g_demo_style);
    const std::string fontLabel = demoFont.family.empty()
        ? "Font follows the game language" : "Font " + demoFont.name;

    card.Text({65,60}, {425,86}, "Demo overlay active", &heading);
    card.Text({65,92}, {425,114}, hdrDesc, &mode);
    card.Text({65,120}, {425,142}, nits, &whitePoint);
    card.Text({65,148}, {425,168}, fontLabel.c_str(), &fontName);
    if (!g_client.Submit(card)) {
        g_mod.LogError("The drawing host rejected the overlay batch; the card was skipped.", "sample_draw");
        card.Clear();
    }
}

// ---------------------------------------------------------------------------
// 滤镜 / 混合 / 渐变 / 离屏表面演示叠加层。
// Filter / blend / gradient / offscreen-surface demo overlay.
//
// 路线说明（面向读代码的人，也对应宿主 src/api/cmm_api_v1.cpp 的真实行为）：
// Routing notes (matching the host's actual behavior in src/api/cmm_api_v1.cpp):
// - 叠加层回调在单位变换下运行，逻辑坐标即设备像素；模组被禁用时宿主自动跳过本层。
//   Overlay callbacks run under an identity transform (logical == device pixels); the host skips
//   this layer automatically while the mod is disabled.
// - 含文字命令的批次走“直通路线”；非普通混合模式、形状渐变字段、离屏作用域只有在
//   “GPU 实例批次路线”（D3D11/D3D12）才被接受。因此所有使用这些特性的批次必须保持无文字，
//   标题文字单独放在第一个批次里。
//   Batches carrying text take the direct route; non-normal blend modes, gradient paint fields and
//   offscreen scopes are only accepted on the GPU instance-batch route (D3D11/D3D12). Every batch
//   using those features therefore stays text-free; captions live in the first batch alone.
// - C++ 封装的 DrawList::Layer() 用 STATE_POP 收尾，而 GPU 批次路线只有 CRIMSON_DRAW_LAYER_END
//   才会闭合图层操作（STATE_POP 只弹状态栈），未闭合的图层会让整帧叠加层渲染失败。所以演示
//   直接手工构造 LAYER_BEGIN/LAYER_END 命令对，两条路线都能正确闭合。
//   The wrapper's DrawList::Layer() closes with STATE_POP, but on the GPU batch route only
//   CRIMSON_DRAW_LAYER_END closes a layer operation (STATE_POP pops the state stack only); an
//   unclosed layer breaks the whole overlay frame. The demo therefore builds explicit
//   LAYER_BEGIN/LAYER_END pairs, which close correctly on both routes.
// ---------------------------------------------------------------------------

// 每组演示批次的提交失败只记录一次，避免渲染循环里每帧刷日志。
// Each demo batch logs a refused submission only once instead of spamming the log every frame.
struct DemoSubmitReport {
    std::atomic<bool> chrome{false};
    std::atomic<bool> filters{false};
    std::atomic<bool> blend{false};
    std::atomic<bool> gameFrame{false};
    std::atomic<bool> offscreen{false};
    std::atomic<bool> backendLogged{false};
};
DemoSubmitReport g_demoReport;

void ReportDemoSubmit(std::atomic<bool>& flag, bool ok, const char* what) {
    if (ok || flag.exchange(true, std::memory_order_relaxed)) return;
    char message[256];
    std::snprintf(message, sizeof(message),
                  "Filter demo: %s batch was refused by the host (submit returned 0).", what);
    g_mod.LogError(message, "filter_demo");
}

// 手工拼装的图层作用域：持有所属的层描述、滤镜链、绘制参数与一对 BEGIN/END 命令。
// 所有指针在同步提交返回前保持有效；对象不可复制/移动（内部指针指向自身成员）。
// Hand-rolled layer scope: owns the layer descriptor, filter chain, paint block and the
// BEGIN/END command pair. All pointers stay valid until the synchronous submission returns;
// the object must not be copied or moved (internal pointers point at its own members).
struct DemoLayerScope {
    CrimsonLayerEffect effect{};
    std::vector<CrimsonLayerFilter> filters;
    CrimsonDrawPaint paint{};
    CrimsonDrawCommand begin{};
    CrimsonDrawCommand end{};

    DemoLayerScope(crimson::Point a, crimson::Point b, float opacity,
                   std::initializer_list<crimson::LayerFilter> chain, bool gameFrame) {
        for (const auto& filter : chain) filters.push_back(filter.value);
        effect.struct_size = sizeof(effect);
        effect.left = a.x; effect.top = a.y; effect.right = b.x; effect.bottom = b.y;
        effect.opacity = opacity;
        effect.filter_count = static_cast<uint32_t>(filters.size());
        effect.filters = filters.empty() ? nullptr : filters.data();
        effect.include_game_frame = gameFrame ? 1 : 0;
        paint.struct_size = sizeof(paint);
        paint.blend_mode = CRIMSON_BLEND_NORMAL;
        paint.gradient_mode = CRIMSON_GRADIENT_AXIS;
        paint.layer = &effect;
        begin.kind = CRIMSON_DRAW_LAYER_BEGIN;
        begin.left = a.x; begin.top = a.y; begin.right = b.x; begin.bottom = b.y;
        begin.paint = &paint;
        begin.state[0] = opacity;
        end.kind = CRIMSON_DRAW_LAYER_END;
    }
    DemoLayerScope(const DemoLayerScope&) = delete;
    DemoLayerScope& operator=(const DemoLayerScope&) = delete;
};

// 把 DrawList 录制的命令复制进手工批次数组。DrawList 必须活到提交返回（其 paint/路径指针被借用）。
// Copy a DrawList's recorded commands into a hand-built batch array. The DrawList must stay alive
// until the submission returns (its paint/path pointers are borrowed).
void AppendRecorded(std::vector<CrimsonDrawCommand>& out, const crimson::DrawList& content) {
    const auto& recorded = content.Commands();
    out.insert(out.end(), recorded.begin(), recorded.end());
}

// 游戏画面滤镜演示叠加层绘制回调：8 个演示面板（图层模糊、投影、游戏帧底图模糊、混合模式、
// 形状渐变、噪点、色彩矩阵+着色、命名离屏表面 @aux/@aux2）。
// Game screen filter demo overlay render callback: 8 demo panels (layer blur, drop shadow,
// game-frame backdrop blur, blend modes, shape gradients, noise, color matrix + tint and
// named offscreen surfaces @aux/@aux2).
void SampleFilterDemoRender(const char*, const CrimsonOverlayRenderContext* ctx, void*) {
    if (!ctx) return;

    // 首次渲染时记录一次后端能力：游戏帧底图只有 Present 后端（被钩的 D3D11/D3D12 呈现路径）提供，
    // 其余后端含 include_game_frame 的整批会被拒绝（返回 0）。
    // Log the backend capability once: only the Present backend (the hooked D3D11/D3D12 present
    // path) provides the game-frame copy; other backends refuse any batch carrying
    // include_game_frame (submit returns 0).
    if (!g_demoReport.backendLogged.exchange(true, std::memory_order_relaxed)) {
        if (g_client.GetOverlayBackend() == CRIMSON_OVERLAY_BACKEND_PRESENT) {
            g_mod.LogInfo("Filter demo: Present backend detected; include_game_frame backdrop blur is active "
                          "(the frame copy arms one frame ahead, so the first frame may show the panel "
                          "before the backdrop arrives).",
                          "filter_demo");
        } else {
            g_mod.LogWarn("Filter demo: the current overlay backend refuses include_game_frame layers; "
                          "the game-frame backdrop panel requires the Present backend.", "filter_demo");
        }
    }

    // 面板网格：两列四行；屏幕太小时整组跳过。
    // Panel grid: two columns by four rows; skip the whole demo on small screens.
    if (ctx->width < 640.0f || ctx->height < 660.0f) return;
    constexpr float kPanelW = 280.0f, kPanelH = 140.0f;
    const float colX[2] = {24.0f, 24.0f + kPanelW + 16.0f};
    const float rowY[4] = {24.0f, 24.0f + (kPanelH + 14.0f), 24.0f + 2.0f * (kPanelH + 14.0f),
                           24.0f + 3.0f * (kPanelH + 14.0f)};
    const auto panel = [&](int col, int row) {
        const crimson::Point a{colX[col], rowY[row]};
        return std::pair<crimson::Point, crimson::Point>{a, {a.x + kPanelW, a.y + kPanelH}};
    };

    const CrimsonColorRGBA kTitleColor{237, 201, 125, 255};
    const CrimsonColorRGBA kCaptionColor{168, 168, 176, 255};

    // 批次 1：面板底板与标题文字。含文字 → 走直通路线，普通图形与文字在该路线完全支持。
    // Batch 1: backplates and captions. Carries text, so it takes the direct route, which fully
    // supports plain shapes and text.
    {
        crimson::DrawList chrome;
        crimson::Paint backplate;
        backplate.color = CrimsonColorRGBA{14, 14, 18, 225};
        CrimsonDrawTextParams titleStyle{};
        titleStyle.struct_size = sizeof(CrimsonDrawTextParams);
        titleStyle.font_size = 14.0f;
        titleStyle.color = &kTitleColor;
        titleStyle.shadowed = 1;
        CrimsonDrawTextParams captionStyle{};
        captionStyle.struct_size = sizeof(CrimsonDrawTextParams);
        captionStyle.font_size = 11.0f;
        captionStyle.color = &kCaptionColor;
        captionStyle.shadowed = 0;
        const char* titles[8] = {"Layer Blur", "Drop Shadow", "Game Frame Backdrop", "Blend Modes",
                                 "Shape Gradients", "Noise Filter", "Color Matrix + Tint",
                                 "Offscreen @aux/@aux2"};
        const char* captions[8] = {
            "Own-content gaussian blur - frosted glass",
            "CRIMSON_LAYER_SHADOW: offset, radius, color",
            "include_game_frame + blur - blurs the live game screen",
            "Multiply / Screen / Add over a gray backdrop",
            "Radial circle + conic rounded rect (mirror tiling)",
            "Deterministic film grain (amount + seed)",
            "Sepia matrix chained with a warm tint",
            "Named surfaces sampled as bitmaps, Add blend"};
        for (int i = 0; i < 8; ++i) {
            const auto cells = panel(i % 2, i / 2);
            const crimson::Point a = cells.first, b = cells.second;
            chrome.Rect(a, b, backplate, 10.0f);
            chrome.Text({a.x + 12.0f, a.y + 7.0f}, {b.x - 12.0f, a.y + 25.0f}, titles[i], &titleStyle);
            chrome.Text({a.x + 12.0f, a.y + 26.0f}, {b.x - 12.0f, a.y + 44.0f}, captions[i], &captionStyle);
        }
        ReportDemoSubmit(g_demoReport.chrome, g_client.Submit(chrome), "panel chrome");
    }

    // 批次 2：四种图层滤镜面板（模糊、投影、噪点、色彩矩阵+着色）。手工 LAYER_BEGIN/LAYER_END
    // 成对出现且批次无文字 → 整批委托进 GPU 实例批次，滤镜在 D3D11/D3D12 上真实执行。
    // Batch 2: four layer-filter panels (blur, shadow, noise, colour matrix + tint). Hand-rolled
    // LAYER_BEGIN/LAYER_END pairs and no text, so the batch delegates to the GPU instance batch
    // where the filters really run on D3D11/D3D12.
    {
        const auto blurPanel = panel(0, 0);
        const auto shadowPanel = panel(1, 0);
        const auto noisePanel = panel(1, 2);
        const auto gradePanel = panel(0, 3);

        std::vector<CrimsonDrawCommand> commands;
        crimson::DrawList blurContent, shadowContent, noiseContent, gradeContent;

        DemoLayerScope blurLayer(blurPanel.first, blurPanel.second, 1.0f,
                                 {crimson::LayerFilter::Blur(7.0f, 0.5f, CRIMSON_BLUR_EDGE_CLAMP)}, false);
        DemoLayerScope shadowLayer(shadowPanel.first, shadowPanel.second, 1.0f,
                                   {crimson::LayerFilter::Shadow(9.0f, {7.0f, 9.0f},
                                                                 CrimsonColorRGBA{0, 0, 0, 255}, 0.0f)},
                                   false);
        DemoLayerScope noiseLayer(noisePanel.first, noisePanel.second, 1.0f,
                                  {crimson::LayerFilter::Noise(0.35f, 20260601u)}, false);
        // 颜色矩阵布局：5 行 × 4 列行主序，前四行是 R/G/B/A 输出对 (R,G,B,A) 输入的系数，
        // 最后一行是加性偏移（与宿主滤镜着色器、像素测试及 CPU 的 Surface::ColorMatrix 一致）。
        // Matrix layout: 5 rows x 4 columns, row-major; the first four rows hold the R/G/B/A output
        // coefficients over (R,G,B,A) inputs and the last row is the additive offset (matches the
        // host filter shader, its pixel tests and the CPU Surface::ColorMatrix helper).
        const std::array<float, 20> kSepia = {
            0.393f, 0.769f, 0.189f, 0.0f, // R out
            0.349f, 0.686f, 0.168f, 0.0f, // G out
            0.272f, 0.534f, 0.131f, 0.0f, // B out
            0.0f,   0.0f,   0.0f,   1.0f, // A out
            0.0f,   0.0f,   0.0f,   0.0f  // additive
        };
        // 着色色按 API 约定取直通 alpha 的暖色（alpha 即强度）。注意：当前宿主在
        // ApplyLayerFilters 里把滤镜颜色分量当原始 0..255 乘数使用（未像其它颜色通路一样除 255），
        // 因此着色面板可能过曝；这是宿主侧的归一化问题，本模组按 API 约定传值。
        // The tint colour follows the API contract (straight alpha, alpha = amount). Note: the
        // current host builds the tint matrix from raw 0..255 components in ApplyLayerFilters
        // (no /255 normalization like every other colour path), so the tint panel may render
        // saturated; that is a host-side normalization issue, and this mod passes values per the
        // API contract.
        DemoLayerScope gradeLayer(gradePanel.first, gradePanel.second, 1.0f,
                                  {crimson::LayerFilter::ColorMatrix(kSepia, 1.0f),
                                   crimson::LayerFilter::Tint(CrimsonColorRGBA{255, 190, 120, 90})},
                                  false);

        // (0,0) 模糊：层内容是清晰的彩色圆，模糊滤镜把它们柔化成磨砂玻璃质感。
        // (0,0) Blur: sharp colored circles as layer content; the filter softens them into frost.
        commands.push_back(blurLayer.begin);
        {
            const crimson::Point centers[3] = {{blurPanel.first.x + 82.0f, blurPanel.first.y + 88.0f},
                                               {blurPanel.first.x + 142.0f, blurPanel.first.y + 88.0f},
                                               {blurPanel.first.x + 202.0f, blurPanel.first.y + 88.0f}};
            const CrimsonColorRGBA colors[3] = {{255, 84, 84, 255}, {84, 255, 150, 255}, {96, 160, 255, 255}};
            for (int i = 0; i < 3; ++i) {
                crimson::Paint dot;
                dot.color = colors[i];
                blurContent.Circle(centers[i], 36.0f, dot);
            }
            crimson::Paint frost;
            frost.color = CrimsonColorRGBA{255, 255, 255, 38};
            blurContent.Rect({blurPanel.first.x + 10.0f, blurPanel.first.y + 48.0f},
                             {blurPanel.second.x - 10.0f, blurPanel.second.y - 10.0f}, frost, 8.0f);
        }
        AppendRecorded(commands, blurContent);
        commands.push_back(blurLayer.end);

        // (1,0) 投影：不透明卡片与金色圆点；投影画在父目标上、内容之下，边界外也可见。
        // (1,0) Shadow: an opaque card and a gold disc; the shadow lands on the parent target
        // beneath the content and stays visible outside the layer bounds.
        commands.push_back(shadowLayer.begin);
        {
            crimson::Paint card;
            card.color = CrimsonColorRGBA{235, 235, 240, 255};
            shadowContent.Rect({shadowPanel.first.x + 38.0f, shadowPanel.first.y + 56.0f},
                               {shadowPanel.second.x - 38.0f, shadowPanel.second.y - 18.0f}, card, 8.0f);
            crimson::Paint disc;
            disc.color = CrimsonColorRGBA{237, 201, 125, 255};
            shadowContent.Circle({shadowPanel.first.x + 140.0f, shadowPanel.first.y + 92.0f}, 15.0f, disc);
        }
        AppendRecorded(commands, shadowContent);
        commands.push_back(shadowLayer.end);

        // (1,2) 噪点：平坦灰面最容易看清确定性胶片颗粒（同种子同像素结果恒定）。
        // (1,2) Noise: flat gray areas show the deterministic film grain best (same seed, same
        // pixel, same result).
        commands.push_back(noiseLayer.begin);
        {
            crimson::Paint gray;
            gray.color = CrimsonColorRGBA{150, 150, 156, 255};
            noiseContent.Rect({noisePanel.first.x + 10.0f, noisePanel.first.y + 48.0f},
                              {noisePanel.second.x - 10.0f, noisePanel.second.y - 10.0f}, gray, 8.0f);
            crimson::Paint band;
            band.color = CrimsonColorRGBA{88, 88, 94, 255};
            noiseContent.Rect({noisePanel.first.x + 10.0f, noisePanel.first.y + 92.0f},
                              {noisePanel.second.x - 10.0f, noisePanel.first.y + 110.0f}, band);
        }
        AppendRecorded(commands, noiseContent);
        commands.push_back(noiseLayer.end);

        // (0,3) 色彩矩阵 + 着色：四条彩虹色带先经棕褐矩阵再叠暖色着色。
        // (0,3) Colour matrix + tint: four rainbow stripes go through the sepia matrix and then
        // the warm tint.
        commands.push_back(gradeLayer.begin);
        {
            const CrimsonColorRGBA stripes[4] = {{220, 60, 60, 255}, {60, 200, 90, 255},
                                                 {70, 110, 230, 255}, {230, 210, 70, 255}};
            for (int i = 0; i < 4; ++i) {
                crimson::Paint stripe;
                stripe.color = stripes[i];
                const float x0 = gradePanel.first.x + 10.0f + 65.0f * static_cast<float>(i);
                gradeContent.Rect({x0, gradePanel.first.y + 48.0f},
                                  {x0 + 65.0f, gradePanel.second.y - 10.0f}, stripe);
            }
        }
        AppendRecorded(commands, gradeContent);
        commands.push_back(gradeLayer.end);

        ReportDemoSubmit(g_demoReport.filters,
                         g_client.Submit(commands.data(), static_cast<uint32_t>(commands.size())),
                         "layer filter panels");
    }

    // 批次 3：混合模式与形状渐变。纯 DrawList 图形、无文字无图层 → 整批走 GPU 路线；非普通
    // 混合模式与渐变字段只有在该路线才被接受（直通路线会整批拒绝）。
    // Batch 3: blend modes and shape gradients. Plain DrawList shapes with no text and no layers,
    // so the batch takes the GPU route - the only route accepting non-normal blend modes and
    // gradient paint fields (the direct route refuses the whole batch).
    {
        crimson::DrawList batch;

        // (1,1) 混合模式：灰色底板上三个重叠圆分别用 Multiply / Screen / Add。
        // (1,1) Blend modes: three overlapping circles with Multiply / Screen / Add over gray.
        {
            const auto cells = panel(1, 1);
            const crimson::Point a = cells.first, b = cells.second;
            crimson::Paint backdrop;
            backdrop.color = CrimsonColorRGBA{120, 120, 128, 255};
            batch.Rect({a.x + 10.0f, a.y + 48.0f}, {b.x - 10.0f, b.y - 10.0f}, backdrop, 8.0f);
            const auto dot = [&](float dx, CrimsonColorRGBA color, crimson::Blend mode) {
                crimson::Paint paint;
                paint.color = color;
                paint.blend = mode;
                batch.Circle({a.x + dx, a.y + 94.0f}, 38.0f, paint);
            };
            dot(95.0f, CrimsonColorRGBA{235, 70, 70, 255}, crimson::Blend::Multiply);
            dot(145.0f, CrimsonColorRGBA{70, 235, 130, 255}, crimson::Blend::Screen);
            dot(195.0f, CrimsonColorRGBA{90, 130, 255, 255}, crimson::Blend::Add);
        }

        // (0,2) 形状渐变：径向渐变圆 + 圆锥渐变圆角矩形（镜像平铺、重复 2 次）。
        // (0,2) Shape gradients: a radial-gradient circle and a conic-gradient rounded rect
        // (mirror tiling, repeated twice).
        {
            const auto cells = panel(0, 2);
            const crimson::Point a = cells.first, b = cells.second;
            crimson::Paint radial;
            radial.color = CrimsonColorRGBA{255, 205, 90, 255};       // 第一色标 / first stop
            radial.colorSecondary = CrimsonColorRGBA{110, 40, 190, 255}; // 第二色标 / second stop
            radial.gradientEnabled = true;
            radial.gradient = crimson::Gradient::Radial;
            radial.tiling = crimson::Tile::Clamp;
            batch.Circle({a.x + 76.0f, a.y + 94.0f}, 44.0f, radial);

            crimson::Paint conic;
            conic.color = CrimsonColorRGBA{80, 220, 255, 255};
            conic.colorSecondary = CrimsonColorRGBA{255, 90, 160, 255};
            conic.gradientEnabled = true;
            conic.gradient = crimson::Gradient::Conic;
            conic.gradientAngle = 0.5f;
            conic.tiling = crimson::Tile::Mirror;
            conic.repeatScale = 2.0f;
            batch.Rect({a.x + 142.0f, a.y + 52.0f}, {b.x - 14.0f, b.y - 14.0f}, conic, 10.0f);
        }

        ReportDemoSubmit(g_demoReport.blend, g_client.Submit(batch), "blend/gradient panels");
    }

    // 批次 4：游戏帧底图模糊（本演示的重点）。include_game_frame=1 让 Present 后端在绘制前把
    // 本帧游戏画面整帧拷进宿主纹理、渲染时铺进层目标，模糊滤镜因此连真实的游戏屏幕一起处理——
    // 面板背后是货真价实的游戏画面模糊，不是模拟效果。独立提交并检查返回值：非 Present 后端
    // 会整批拒绝（返回 0），这里只记录一次错误，不影响其它演示批次。宿主每次提交都直接拷贝副本、模糊
    // 逐帧直接执行；唯一的保护是获取失败时的保底——取不到新副本时继续用上一份尺寸格式匹配的有效副本，
    // 不降级成无底图，因此不会闪烁。首帧在首次拷贝完成前可能还没有底图；HDR PQ 下副本格式与层目标
    // 不一致时宿主按既有口径降级并记录日志。
    // Batch 4: game-frame backdrop blur (the point of this demo). include_game_frame=1 makes the
    // Present backend copy the whole game frame into a host texture before drawing and seed it
    // into the layer target, so the blur filter processes the real game screen behind the panel -
    // not a simulated effect. Submitted and checked separately: non-Present backends refuse the
    // whole batch (returns 0), which is logged once here without affecting the other batches. The host copies
    // directly on every submit and runs the blur directly every frame; the only protection is the fail-safe
    // on acquisition failure — when no new copy can be taken, the last valid copy with matching size and
    // format keeps being used instead of degrading to no backdrop, so it does not flicker. The first frame
    // may lack the backdrop until the first capture completes; under HDR PQ a format mismatch makes the host
    // degrade the layer with a logged line.
    {
        const auto cells = panel(0, 1);
        const crimson::Point a = cells.first, b = cells.second;
        // 内容区：标题与说明文字仍由批次 1 画在底板上。模糊层只覆盖内容区——层目标会被整帧游戏画面
        // 不透明铺底，层范围若取整个面板，合成时就会把标题栏一起盖掉，并在面板上缘切出一道硬边。
        // Content area: the title and caption stay on the batch-1 backplate. The blur layer covers only the
        // content area — the layer target is seeded with the opaque full game frame, so full-panel layer
        // bounds would composite over the title strip too and cut a hard edge across the panel top.
        const crimson::Point contentA{a.x + 8.0f, a.y + 48.0f};
        const crimson::Point contentB{b.x - 8.0f, b.y - 8.0f};
        std::vector<CrimsonDrawCommand> commands;
        crimson::DrawList content;
        DemoLayerScope layer(contentA, contentB, 1.0f,
                             {crimson::LayerFilter::Blur(14.0f, 0.6f, CRIMSON_BLUR_EDGE_CLAMP)}, true);
        commands.push_back(layer.begin);
        crimson::Paint frost;
        frost.color = CrimsonColorRGBA{255, 255, 255, 30};
        // 磨砂层填满整个图层范围且取直角：合成四边形由此被不透明内容完全覆盖。边框已按要求整段删除，
        // 模糊逐帧直接执行（宿主不做任何缓存或节流）。
        // The frost fills the whole layer bounds with square corners, so the composite quad is fully covered
        // by opaque content. The border stroke is deleted entirely as requested, and the blur runs directly
        // every frame (the host applies no cache or throttle).
        content.Rect(contentA, contentB, frost, 0.0f);
        AppendRecorded(commands, content);
        commands.push_back(layer.end);
        ReportDemoSubmit(g_demoReport.gameFrame,
                         g_client.Submit(commands.data(), static_cast<uint32_t>(commands.size())),
                         "game-frame backdrop blur");
    }

    // 批次 5：命名离屏表面 @aux/@aux2。C++ 的 DrawList 没有离屏作用域的封装，这里直接构造
    // OFFSCREEN_BEGIN/END 与 SURFACE_REGION 命令：先把内容画进命名表面（与主目标同尺寸、跨帧复用），
    // 再把表面的一块像素区域当位图采样回主目标，第二块与第一块重叠并用 Add 混合叠加。
    // 批次无文字 → 走 GPU 实例批次路线，离屏表面只有在该路线实现（D3D11/D3D12）。
    // Batch 5: named offscreen surfaces @aux/@aux2. The C++ DrawList has no offscreen-scope
    // wrapper, so the demo builds OFFSCREEN_BEGIN/END and SURFACE_REGION commands directly:
    // content is drawn into the named surfaces first (same size as the main target, reused across
    // frames), then a pixel region of each surface is sampled back into the main target as a
    // bitmap, the second overlapping the first with Add blending. No text, so the batch takes the
    // GPU instance-batch route - the only route implementing named offscreen surfaces (D3D11/D3D12).
    {
        const auto cells = panel(1, 3);
        const crimson::Point a = cells.first, b = cells.second;
        // 采样源区域（表面像素坐标；叠加层回调在单位变换下运行，逻辑坐标即设备像素）。
        // Source regions in surface pixels; overlay callbacks run under an identity transform, so
        // logical coordinates are device pixels here.
        const float rcW = 210.0f, rcH = 140.0f;
        const float rcX = ctx->width * 0.5f - rcW * 0.5f;
        const float rcY = ctx->height * 0.5f - rcH * 0.5f;
        const float rc2X = rcX + 130.0f, rc2Y = rcY + 90.0f;

        std::vector<CrimsonDrawCommand> commands;
        crimson::DrawList auxContent, aux2Content;

        // @aux：按色清屏后画三个亮色圆与两条白色斜线。
        // @aux: clear to a colour, then three bright circles and two white diagonal streaks.
        CrimsonDrawPaint auxPaint{};
        auxPaint.struct_size = sizeof(auxPaint);
        auxPaint.surface = "@aux";
        auxPaint.flags = CRIMSON_PAINT_CLEAR;
        CrimsonDrawCommand auxBegin{};
        auxBegin.kind = CRIMSON_DRAW_OFFSCREEN_BEGIN;
        auxBegin.left = a.x; auxBegin.top = a.y; auxBegin.right = b.x; auxBegin.bottom = b.y; // 包围框被忽略 / bounds ignored
        auxBegin.color = CrimsonColorRGBA{18, 22, 40, 255}; // 清屏色按预乘 BGRA 原样写入 / verbatim premultiplied BGRA clear
        auxBegin.paint = &auxPaint;
        commands.push_back(auxBegin);
        {
            const CrimsonColorRGBA dotColors[3] = {{255, 90, 90, 255}, {90, 255, 150, 255}, {100, 150, 255, 255}};
            for (int i = 0; i < 3; ++i) {
                crimson::Paint dot;
                dot.color = dotColors[i];
                auxContent.Circle({rcX + 55.0f + 50.0f * static_cast<float>(i), rcY + 70.0f}, 30.0f, dot);
            }
            crimson::Paint streak;
            streak.color = CrimsonColorRGBA{255, 255, 255, 110};
            streak.stroke = 3.0f;
            auxContent.Line({rcX + 12.0f, rcY + 128.0f}, {rcX + 198.0f, rcY + 12.0f}, streak);
            auxContent.Line({rcX + 12.0f, rcY + 92.0f}, {rcX + 150.0f, rcY + 12.0f}, streak);
        }
        AppendRecorded(commands, auxContent);
        CrimsonDrawCommand auxEnd{};
        auxEnd.kind = CRIMSON_DRAW_OFFSCREEN_END;
        commands.push_back(auxEnd);

        // @aux2：透明清屏后画一个粗圆环与一个洋红圆盘。
        // @aux2: transparent clear, then a bold ring and a magenta disc.
        CrimsonDrawPaint aux2Paint{};
        aux2Paint.struct_size = sizeof(aux2Paint);
        aux2Paint.surface = "@aux2";
        aux2Paint.flags = CRIMSON_PAINT_CLEAR;
        CrimsonDrawCommand aux2Begin{};
        aux2Begin.kind = CRIMSON_DRAW_OFFSCREEN_BEGIN;
        aux2Begin.left = a.x; aux2Begin.top = a.y; aux2Begin.right = b.x; aux2Begin.bottom = b.y;
        aux2Begin.color = CrimsonColorRGBA{0, 0, 0, 0};
        aux2Begin.paint = &aux2Paint;
        commands.push_back(aux2Begin);
        {
            crimson::Paint ring;
            ring.color = CrimsonColorRGBA{255, 220, 90, 255};
            ring.stroke = 6.0f;
            aux2Content.Circle({rc2X + 105.0f, rc2Y + 70.0f}, 42.0f, ring);
            crimson::Paint disc;
            disc.color = CrimsonColorRGBA{255, 80, 200, 255};
            aux2Content.Circle({rc2X + 70.0f, rc2Y + 95.0f}, 20.0f, disc);
        }
        AppendRecorded(commands, aux2Content);
        CrimsonDrawCommand aux2End{};
        aux2End.kind = CRIMSON_DRAW_OFFSCREEN_END;
        commands.push_back(aux2End);

        // 采样回主目标：210x140（3:2）的源区域映射到 108x72 的预览框；第二块与第一块重叠并用
        // Add 混合，重叠处能直接看到叠加效果。tint 全零表示不着色。
        // Sample back into the main target: the 210x140 (3:2) source regions map onto 108x72
        // preview boxes; the second overlaps the first and blends with Add so the overlap shows
        // the additive result directly. An all-zero tint means no tinting.
        CrimsonDrawPaint sampleAux{};
        sampleAux.struct_size = sizeof(sampleAux);
        sampleAux.surface = "@aux";
        sampleAux.surface_source[0] = rcX;
        sampleAux.surface_source[1] = rcY;
        sampleAux.surface_source[2] = rcX + rcW;
        sampleAux.surface_source[3] = rcY + rcH;
        CrimsonDrawCommand sampleA{};
        sampleA.kind = CRIMSON_DRAW_SURFACE_REGION;
        sampleA.left = a.x + 14.0f; sampleA.top = a.y + 50.0f;
        sampleA.right = sampleA.left + 108.0f; sampleA.bottom = sampleA.top + 72.0f;
        sampleA.paint = &sampleAux;
        commands.push_back(sampleA);

        CrimsonDrawPaint sampleAux2{};
        sampleAux2.struct_size = sizeof(sampleAux2);
        sampleAux2.surface = "@aux2";
        sampleAux2.blend_mode = CRIMSON_BLEND_ADD;
        sampleAux2.surface_source[0] = rc2X;
        sampleAux2.surface_source[1] = rc2Y;
        sampleAux2.surface_source[2] = rc2X + rcW;
        sampleAux2.surface_source[3] = rc2Y + rcH;
        CrimsonDrawCommand sampleB{};
        sampleB.kind = CRIMSON_DRAW_SURFACE_REGION;
        sampleB.left = a.x + 80.0f; sampleB.top = a.y + 62.0f;
        sampleB.right = sampleB.left + 108.0f; sampleB.bottom = sampleB.top + 72.0f;
        sampleB.paint = &sampleAux2;
        commands.push_back(sampleB);

        ReportDemoSubmit(g_demoReport.offscreen,
                         g_client.Submit(commands.data(), static_cast<uint32_t>(commands.size())),
                         "offscreen @aux/@aux2 surfaces");
    }
}

// 导出回调：按钮点击计数并刷新动态标题，或打开第三层完全自绘页面，或彻底变形设置项
// Exported callback: count clicks, update dynamic title, open 3rd page, or thoroughly transform setting item
void SampleOnButtonClicked(const char*, const char* key, void*) {
    if (!key) return;
    if (std::strcmp(key,"General.SingleInput")==0 || std::strcmp(key,"General.MultilineInput")==0) {
        ShowInputDemo(std::strcmp(key,"General.MultilineInput")==0);
        return;
    }
    if (std::strcmp(key,"General.TransparentPage")==0) {
        CrimsonCustomPageOptions options{};
        options.struct_size = sizeof(options);
        options.flags = CRIMSON_PAGE_TRANSPARENT;
        options.callbacks = {&SampleCustomPageEnter, &SampleCustomPageRender, &SampleCustomPageInput, &SampleCustomPageExit};
        if (!g_mod.OpenPage("sample_transparent_page", options)) {
            CrimsonDialogOptions error{}; error.message = g_dialog_demo.chinese ? "透明页面暂不可用，请更新菜单。" : "Transparent pages are unavailable. Update the menu.";
            g_mod.ShowDialog(error);
        }
        return;
    }
    if (std::strcmp(key, "General.ShowDialog") == 0) {
        ShowSampleDialog(false);
    } else if (std::strcmp(key, "General.ShowHoldDialog") == 0) {
        ShowSampleDialog(true);
    } else if (std::strcmp(key, "General.ShowKnowledge") == 0) {
        ShowKnowledgePopupDemo(true);
    } else if (std::strcmp(key, "General.ShowKnowledgeNoImage") == 0) {
        ShowKnowledgePopupDemo(false);
    } else if (std::strcmp(key, "General.ResetAll") == 0) {
        ++g_reset_clicked_count;
    } else if (std::strcmp(key, "General.DynamicTitle") == 0) {
        ++g_dynamic_click_count;
        UpdateDynamicTitle();
    } else if (std::strcmp(key, "General.TransformItem") == 0) {
        // 调用 UpdateItem 彻底修改一个选项的所有数据（类型、值、约束、标题、说明等）
        // Call UpdateItem to thoroughly modify all data of an option (type, value, constraints, title, desc, etc.)
        ++g_transform_click_count;
        static const char* kDynamicOptions[] = { "Mode Alpha", "Mode Beta", "Mode Gamma" };
        if (g_transform_click_count % 2 == 1) {
            auto slider = crimson::Slider("General.DynamicItem",
                                          "动态选项 (已实时变更为浮点滑块)",
                                          75.0f, 0.0f, 100.0f, 2.5f, "%.1f",
                                          "已通过 UpdateItem 彻底修改为滑块类型与全新数值约束！");
            slider.current_value = crimson::Value(75.0f);
            g_mod.UpdateItem("tab_general", slider);
        } else {
            auto drop = crimson::Dropdown("General.DynamicItem",
                                          "动态选项 (已实时变更为下拉枚举)",
                                          1, kDynamicOptions,
                                          "已通过 UpdateItem 彻底修改为下拉框类型与枚举选项！");
            drop.current_value = crimson::Value(1);
            g_mod.UpdateItem("tab_general", drop);
        }
    } else if (std::strcmp(key, "General.OpenCustomPage") == 0) {
        CrimsonModCustomPageCallbacks cbs{};
        cbs.on_enter = &SampleCustomPageEnter;
        cbs.on_render = &SampleCustomPageRender;
        cbs.on_input = &SampleCustomPageInput;
        cbs.on_exit = &SampleCustomPageExit;
        g_mod.OpenPage("sample_custom_page", cbs);
    }
}

// 通过回调组注册的按钮回调（仅计数）
// Button callback registered through the callback group (counter only)
void SampleRegisteredButtonCb(const char*, const char*, void*) {
    ++g_button_handler_count;
}

// 通过回调组注册的激活回调（仅计数）
// Item activation callback registered through the callback group (counter only)
void SampleRegisteredActivatedCb(const char*, const char*, const char*, void*) {
    ++g_activated_handler_count;
}

// 导出回调：恢复默认设置（tab_key 为空表示全部页签）
// Exported callback: restore defaults (null tab_key means all tabs)
void SampleResetDefaults(const char* tab_key, void*) {
    if (!tab_key || std::strcmp(tab_key, "tab_general") == 0) {
        g_demo_enabled = false;
        SetDemoOverlayEnabled(false);
        g_scale_num = 100;
        g_preset_mode = 0;
        g_label = "Crimson";
        g_notes = "Line 1\nLine 2";
        g_date = "2026-11-21";
        g_time = "11:30:00";
        g_hotkey = "LeftTrigger,RightTrigger";
        g_demo_hotkey = "F2";
        g_toast_hotkey = "F9";
        g_multi_flags = 5;
        g_spawn_range = "15,65";
        g_open_file_path.clear();
        g_export_folder_path.clear();
        g_save_preset_path.clear();
    }
    if (!tab_key || std::strcmp(tab_key, "tab_visuals") == 0) {
        g_demo_opacity = 0.85f;
        g_demo_style = 1;
        g_demo_color = { 255, 210, 146, 255 };
        SetDemoFont("Auto");
    }
}

// 导出回调：接收已加载页签的保存快照并记录字体值，供测试验证保存回调。
// Exported callback: receive the save snapshot from loaded tabs and record the font value for save-callback verification.
void SampleOnSaveConfig(const CrimsonModConfigEntry* entries, std::uint32_t count, void*) {
    ++g_save_called_count;
    g_saved_entries_count = static_cast<int>(count);
    for (uint32_t i = 0; entries && i < count; ++i) {
        const auto& entry = entries[i];
        if (entry.item_key && std::strcmp(entry.item_key, "Visuals.Font") == 0 && entry.value.type == CRIMSON_VALUE_STRING) {
            std::lock_guard<std::mutex> lock(g_demo_font_mutex);
            g_saved_demo_font = entry.value.str_val ? entry.value.str_val : "";
        }
    }
}

// 注册线程的停止事件与线程句柄
// Stop event and thread handle of the registration worker
HANDLE g_stop_event = nullptr;
HANDLE g_reg_thread = nullptr;

// 宿主在渲染线程触发快捷键，无需后台轮询；回调只更新模组状态。
// The host triggers shortcuts on the render thread without background polling; the callback only updates mod state.
void SampleHotkeyTriggered(const CrimsonHotkeyEvent*, void*) {
    g_demo_enabled = !g_demo_enabled;
    SetDemoOverlayEnabled(g_demo_enabled);
    UpdateDynamicTitle();
}

// 依次触发三种 Toast 外观，便于在游戏中逐项核对。
// Cycle the three Toast appearances for in-game inspection.
void SampleToastTriggered(const CrimsonHotkeyEvent*, void*) {
    static int step = 0;
    CrimsonToast toast = CrimsonToastDefaults();
    switch (step++ % 3) {
        case 0:
            toast.style = CRIMSON_TOAST_SHORT;
            toast.message = "示例模组：设置已保存";
            break;
        case 1:
            toast.style = CRIMSON_TOAST_PANEL;
            toast.title = "示例面板";
            toast.subtitle = "可选副标题";
            toast.message = "面板样式复用游戏知识提示的文本区域与原生标签背景。";
            toast.duration_ms = 4000;
            break;
        default:
            toast.style = CRIMSON_TOAST_EVENT;
            toast.title = "出征任务完成";
            toast.subtitle = "副标题排在标题下方";
            toast.message = "事件样式复用游戏出征任务通知的材质、轨道与字体。";
            break;
    }
    g_mod.ShowToast(toast);
}

// 后台工作线程：重试注册模组，直到成功或收到停止事件。
// Background worker thread: retry mod registration until success or stop event.
DWORD WINAPI RegisterWorker(void*) {
    CrimsonModRegistration reg{};
    // 当前 SDK 的 Mod::Register 自动填写 ABI 版本、结构大小与构造时绑定的模组 ID。
    // The current SDK's Mod::Register supplies the ABI version, structure size and ID bound at construction.
    reg.fallback_name = "Sample Demo Mod";
    reg.mod_version = "1.0.0";
    reg.mod_author = "dofo7777, Daebak, Ahplla, Ratrider";
    reg.has_homepage = 1;
    reg.get_mod_info = &SampleGetModInfo;
    reg.get_tabs = &SampleGetTabs;
    reg.get_tab_content = &SampleGetTabContent;
    reg.get_homepage = &SampleGetHomepage;
    reg.on_setting_changed = &SampleOnSettingChanged;
    reg.on_button_clicked = &SampleOnButtonClicked;
    reg.reset_defaults = &SampleResetDefaults;
    reg.on_save_config = &SampleOnSaveConfig;
    reg.on_custom_row_enter = &SampleCustomRowEnter;
    reg.on_custom_row_exit = &SampleCustomRowExit;
    reg.on_custom_row_render = &SampleCustomRowRender;
    reg.on_custom_row_input = &SampleCustomRowInput;

    // 如果测试宿主进程直接导出接口则跳过宿主模块等待；真实游戏中等待宿主并在缺失时弹窗提示。
    // Skip the host-module prompt when hosted directly by a unit-test executable; in-game wait for the host and prompt if missing.
    if (!g_client.Connect() && !crimson::RequireHost("Crimson Sample Mod")) return 0;

    // 最多重试 100 次，每次间隔 100ms
    // Retry up to 100 times with a 100ms interval
    bool registered = false;
    for (int i = 0; i < 100; ++i) {
        if (g_client.Connect() && g_mod.Register(reg)) {
            // 示例：键盘快捷键接受功能键，保留菜单开关键 F5；宿主复制名单，可使用局部数组。
            // Example: accept function keys for the shortcut but reserve menu-toggle F5; the host copies local lists.
            const uint32_t reservedKeys[]={VK_F5};
            CrimsonBindingFilter filter{sizeof(CrimsonBindingFilter),CRIMSON_BIND_FUNCTION,nullptr,0,reservedKeys,1};
            g_mod.SetBindingFilter("","General.DemoHotkey",&filter);
            CrimsonItemCallbacks buttonCallbacks{&SampleRegisteredButtonCb, nullptr, nullptr, nullptr};
            g_mod.SetItemCallbacks("General.ResetAll", &buttonCallbacks);
            CrimsonItemCallbacks activationCallbacks{nullptr, nullptr, &SampleRegisteredActivatedCb, nullptr};
            g_mod.SetItemCallbacks("General.Enabled", &activationCallbacks);
            // 作者为每个控件分别声明：菜单与轮盘、仅菜单、仅轮盘；玩家自行添加快捷入口。
            // Authors declare each control separately: menu and wheel, menu only, or wheel only; players add their own shortcuts.
            // 旧宿主不支持 ONLY 时返回失败，该示例继续使用完整菜单中的原控件。
            // An older host returns failure for unsupported ONLY flags, so this example keeps the original full-menu control.
            g_mod.SetItemRadial("tab_general", "General.Enabled", CRIMSON_RADIAL_DEFAULT);
            g_mod.SetItemRadial("tab_general", "General.ResetAll", CRIMSON_RADIAL_HIDE);
            g_mod.SetItemRadial("tab_general", "General.Preset", CRIMSON_RADIAL_ONLY);
            static constexpr float kFrameSamples[] = { 16.2f, 16.6f, 15.8f, 17.1f, 16.4f, 15.9f, 16.5f, 16.3f, 16.0f, 16.8f, 16.1f, 16.4f };
            static constexpr float kCpuSamples[] = { 4.1f, 4.4f, 3.9f, 4.8f, 4.2f, 3.8f, 4.3f, 4.0f, 3.9f, 4.5f, 4.1f, 4.2f };
            static constexpr float kGpuSamples[] = {9.2f, 9.5f, 10.1f, 9.8f, 10.6f, 11.0f, 10.4f, 9.3f, 9.9f, 10.2f, 9.6f, 9.8f};
            static constexpr float kUiSamples[] = {.18f, .24f, .19f, .21f, .42f, .31f, .28f, .23f, .29f, .26f, .17f, .19f};
            const CrimsonChartSeries chartSeries[]{
                { "Frame", kFrameSamples, static_cast<uint32_t>(std::size(kFrameSamples)), 32u, {249, 213, 152, 255}, 0u },
                { "GPU", kGpuSamples, static_cast<uint32_t>(std::size(kGpuSamples)), 32u, {}, 0u },
                { "UI", kUiSamples, static_cast<uint32_t>(std::size(kUiSamples)), 32u, {}, 0u },
                { "CPU",   kCpuSamples,   static_cast<uint32_t>(std::size(kCpuSamples)),   32u, {130, 198, 255, 255}, 0u },
            };
            CrimsonChart demoChart{};
            demoChart.struct_size = sizeof(demoChart);
            demoChart.kind = CRIMSON_CHART_LINE;
            demoChart.flags = CRIMSON_CHART_FIXED_Y_MIN | CRIMSON_CHART_SPLIT_SERIES;
            demoChart.height_rows = 3u;
            demoChart.y_min = 0.0f;
            demoChart.value_format = "%.1f ms";
            demoChart.series = chartSeries;
            demoChart.series_count = static_cast<uint32_t>(std::size(chartSeries));
            if (!g_mod.SetItemChart("tab_general", "General.PerfChart", &demoChart)) {
                demoChart.flags = CRIMSON_CHART_FIXED_Y_MIN;
                g_mod.SetItemChart("tab_general", "General.PerfChart", &demoChart);
            }
            CrimsonOverlayLayer layer{CRIMSON_OVERLAY_ALL, "Demo Overlay", &SampleOverlayRender, nullptr, 10, g_demo_enabled};
            g_mod.SetOverlay("sample_demo_overlay", &layer);
            // 滤镜演示叠加层：内容全部绘制在模组自己的叠加层上，不改动宿主菜单自身外观；
            // 模组注销时宿主自动移除该层，无需显式移除。初始启用状态与 g_filter_demo_enabled 保持一致。
            // Filter demo overlay: everything draws on the mod's own layer and the host menu's own
            // appearance is untouched; the host removes the layer automatically when the mod
            // unregisters. Initial enabled state matches g_filter_demo_enabled.
            CrimsonOverlayLayer filterLayer{CRIMSON_OVERLAY_ALL, "Filter Demo", &SampleFilterDemoRender, nullptr, 5, g_filter_demo_enabled};
            g_mod.SetOverlay(kFilterDemoLayer, &filterLayer);
            // 关联设置项后自动使用当前值，菜单改键无需模组再次注册或轮询。
            // 启用宿主托管设置存储与托管日志（默认 5 份轮转、与宿主同格式）
            // Enable host-managed settings persistence and managed logging (default 5-file rotation in host format)
            g_mod.EnableHostPersistence();
            g_mod.ConfigureLog(5, CRIMSON_LOG_INFO);
            g_mod.LogInfo("Sample mod registered with host persistence and managed logging", "lifecycle");

            // Item listeners follow current values automatically without mod polling or registration after rebinding.
            if (!g_mod.ListenItemHotkey("demo_keyboard", "tab_general", "General.DemoHotkey", &SampleHotkeyTriggered) ||
                !g_mod.ListenItemHotkey("demo_gamepad", "tab_general", "General.Hotkey", &SampleHotkeyTriggered) ||
                !g_mod.ListenItemHotkey("toast_demo", "tab_general", "General.ToastDemo", &SampleToastTriggered)) {
                g_mod.LogError("Failed to register sample mod hotkey listeners", "lifecycle");
                g_mod.Unregister();
                return 0;
            }
            // 初始与 g_demo_enabled=false 保持一致，避免空闲时常驻合成叠加层
            // Match initial g_demo_enabled=false so the overlay layer does not composite while disabled
            registered = true;
            break;
        }
        // 收到停止信号（或等待出错）立即退出
        // Exit immediately when the stop event is signaled (or the wait fails)
        if (WaitForSingleObject(g_stop_event, 100) != WAIT_TIMEOUT) return 0;
    }
    if (!registered) return 0;

    // 额外注册两个演示模组，用于实机验证“模组列表直达第三层自绘页”和“设置页内自绘页签”以及全部嵌入式组件
    // Register two extra demo mods for live testing of direct third-level custom entry pages, custom settings tabs, and all embedded widgets
    {
        static crimson::Mod s_customPageMod(g_client, "sample_custom_page_mod");
        static crimson::Mod s_customTabMod(g_client, "sample_custom_tab_mod");
        struct ShowcaseState {
            bool toggleA = true;
            float sliderA = 0.65f;
            int numberA = 42;
            int dropdownA = 1;
            std::string keybindA = "Keyboard:F8";
            std::string textA = "Demo";
            float scrollOffset = 0.0f;
            uint32_t subTab = 0;
            bool sectionExpanded = true;
            int buttonClicks = 0;
        };
        static ShowcaseState s_showcase;

        auto fillShowcaseTab = [](const char* tab_key, const char* lang_code, CrimsonModTabContent* out_content, void*) -> int {
            const bool zh = lang_code && std::strncmp(lang_code, "zho", 3) == 0;
            static CrimsonModSettingItem items[8]{};
            static const char* dropdownOptsEn[] = {"Low", "Medium", "High"};
            static const char* dropdownOptsZh[] = {"低", "中", "高"};
            static std::string statusBuf;

            items[0] = crimson::Toggle("Showcase.Toggle", zh ? "演示开关" : "Demo Toggle", s_showcase.toggleA);
            items[1] = crimson::Slider("Showcase.Slider", zh ? "演示滑块" : "Demo Slider", s_showcase.sliderA, 0.0f, 1.0f, 0.05f, "%.2f");
            items[2] = crimson::IntSlider("Showcase.Number", zh ? "演示数字" : "Demo Number", s_showcase.numberA, 0, 100, 5);
            items[2].control_type = CRIMSON_CONTROL_NUMBER;
            items[3] = crimson::Dropdown("Showcase.Dropdown", zh ? "演示预设" : "Demo Preset",
                                         s_showcase.dropdownA, zh ? dropdownOptsZh : dropdownOptsEn);
            items[4] = crimson::Button("Showcase.Apply", zh ? "应用测试" : "Apply Test", zh ? "执行" : "Run");
            items[5] = crimson::Keybind("Showcase.Keybind", zh ? "演示热键" : "Demo Keybind", s_showcase.keybindA.c_str());
            items[6] = crimson::Text("Showcase.Text", zh ? "演示文本" : "Demo Text", s_showcase.textA.c_str(), 64);
            statusBuf = zh ? ("点击次数: " + std::to_string(s_showcase.buttonClicks)) : ("Clicks: " + std::to_string(s_showcase.buttonClicks));
            items[7] = crimson::Item(CRIMSON_CONTROL_STATUS_BADGE, "Showcase.Status", zh ? "运行状态" : "Status", crimson::Value(statusBuf.c_str()));
            items[7].constraints.status_tone = CRIMSON_STATUS_OK;
            items[7].read_only = 1;

            static CrimsonModSection sec{};
            sec.key = "sec_showcase";
            sec.title = zh ? "嵌入式控件演示" : "Embedded Controls Showcase";
            sec.items = items;
            sec.item_count = (std::strcmp(tab_key, "tab_standard") == 0) ? 8u : 0u;
            out_content->sections = &sec;
            out_content->section_count = (sec.item_count > 0u) ? 1u : 0u;
            return 1;
        };

        auto onShowcaseSetting = [](const char*, const char* item_key, const CrimsonSettingValue* val, void*) {
            if (!item_key || !val) return;
            if (std::strcmp(item_key, "Showcase.Toggle") == 0 && val->type == CRIMSON_VALUE_BOOL) s_showcase.toggleA = val->bool_val != 0;
            else if (std::strcmp(item_key, "Showcase.Slider") == 0 && val->type == CRIMSON_VALUE_FLOAT) s_showcase.sliderA = val->float_val;
            else if (std::strcmp(item_key, "Showcase.Number") == 0 && val->type == CRIMSON_VALUE_INT) s_showcase.numberA = val->int_val;
            else if (std::strcmp(item_key, "Showcase.Dropdown") == 0 && val->type == CRIMSON_VALUE_INT) s_showcase.dropdownA = val->int_val;
            else if (std::strcmp(item_key, "Showcase.Keybind") == 0 && val->type == CRIMSON_VALUE_STRING && val->str_val) s_showcase.keybindA = val->str_val;
            else if (std::strcmp(item_key, "Showcase.Text") == 0 && val->type == CRIMSON_VALUE_STRING && val->str_val) s_showcase.textA = val->str_val;
        };

        auto onShowcaseButton = [](const char*, const char* item_key, void*) {
            if (item_key && std::strcmp(item_key, "Showcase.Apply") == 0) ++s_showcase.buttonClicks;
        };

        auto renderShowcaseCanvas = [](const char* mod_id, const CrimsonCustomRenderContext* ctx) {
            const bool zh = ctx->lang_code && std::strncmp(ctx->lang_code, "zho", 3) == 0;
            const float x = ctx->left + 20.0f;
            const float w = std::min(760.0f, (ctx->right - ctx->left) - 60.0f);

            g_client.Api().draw_panel_sheet(ctx->left + 8.0f, ctx->top + 8.0f, ctx->right - 8.0f, ctx->bottom - 8.0f, 0.92f);

            const char* subTitlesEn[] = {"Controls", "Widgets & Theme"};
            const char* subTitlesZh[] = {"嵌入式控件", "组件与配色"};
            CrimsonTabBarDrawOptions tb{};
            tb.struct_size = sizeof(tb);
            tb.titles = zh ? subTitlesZh : subTitlesEn;
            tb.tab_count = 2;
            tb.active_index = s_showcase.subTab;
            // 使用标准 32px 高度（21px 页签文字区 + 11px 底部指示线空间）
            // Use the standard 32px height (21px tab label box + 11px bottom underline space)
            g_client.Api().draw_tab_bar(x, ctx->top + 14.0f, x + w, ctx->top + 46.0f, &tb, &s_showcase.subTab);

            CrimsonScrollbarDrawOptions sb{};
            sb.struct_size = sizeof(sb);
            sb.offset = s_showcase.scrollOffset;
            sb.content_height = 680.0f;
            sb.viewport_height = std::max(200.0f, (ctx->bottom - ctx->top) - 90.0f);
            g_client.Api().draw_scrollbar(x, ctx->top + 68.0f, x + w + 24.0f, ctx->bottom - 20.0f, &sb, &s_showcase.scrollOffset);

            const float yBase = ctx->top + 72.0f - s_showcase.scrollOffset;
            CrimsonSectionHeaderDrawOptions sec{};
            sec.struct_size = sizeof(sec);
            sec.title = zh ? "可折叠分组（点击切换）" : "Collapsible Section (Click to Toggle)";
            sec.flags = CRIMSON_SECTION_HEADER_COLLAPSIBLE | (s_showcase.sectionExpanded ? CRIMSON_SECTION_HEADER_EXPANDED : 0u);
            if (g_client.Api().draw_section_header(x, yBase, x + w, yBase + 46.0f, &sec) & CRIMSON_CONTROL_STATE_ACTIVATED) {
                s_showcase.sectionExpanded = !s_showcase.sectionExpanded;
            }

            if (s_showcase.subTab == 0u && s_showcase.sectionExpanded) {
                const char* keys[] = {"Showcase.Toggle", "Showcase.Slider", "Showcase.Number", "Showcase.Dropdown",
                                      "Showcase.Apply", "Showcase.Keybind", "Showcase.Text", "Showcase.Status"};
                for (int i = 0; i < 8; ++i) {
                    const float rowTop = yBase + 54.0f + i * 58.0f;
                    const uint32_t st = g_client.Api().draw_control(mod_id, "tab_standard", keys[i], x, rowTop, x + w, rowTop + 53.0f, nullptr);
                    if ((st & CRIMSON_CONTROL_STATE_EXIT_DOWN) && i + 1 < 8) {
                        g_client.Api().focus_control(mod_id, "tab_standard", keys[i + 1]);
                    } else if ((st & CRIMSON_CONTROL_STATE_EXIT_UP) && i > 0) {
                        g_client.Api().focus_control(mod_id, "tab_standard", keys[i - 1]);
                    }
                }
            } else if (s_showcase.subTab == 1u) {
                CrimsonKeyguideDrawOptions kg{};
                kg.struct_size = sizeof(kg);
                kg.label = zh ? "按键按钮演示" : "Keyguide Button";
                kg.keyboard_vk = 'F';
                kg.gamepad_button = 0x1000u;
                if (g_client.Api().draw_keyguide(x, yBase + 60.0f, x + 280.0f, yBase + 100.0f, &kg) & CRIMSON_CONTROL_STATE_ACTIVATED) {
                    ++s_showcase.buttonClicks;
                }
                CrimsonKeyguideDrawOptions kgIcon{};
                kgIcon.struct_size = sizeof(kgIcon);
                kgIcon.keyboard_vk = CRIMSON_KEY_HINT_PACK_VK2('Q', 'E');
                kgIcon.gamepad_button = 0x0300u;
                g_client.Api().draw_keyguide(x + 300.0f, yBase + 60.0f, x + 420.0f, yBase + 100.0f, &kgIcon);
            }
        };

        CrimsonModRegistration regPage{};
        regPage.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
        regPage.struct_size = sizeof(regPage);
        regPage.mod_id = "sample_custom_page_mod";
        regPage.fallback_name = "Sample Custom Page Mod";
        regPage.mod_version = "2.0.0";
        regPage.mod_author = "Sample";
        regPage.get_mod_info = [](const char* lang, CrimsonModInfo* out, void*) -> int {
            const bool zh = lang && std::strncmp(lang, "zho", 3) == 0;
            out->mod_name = zh ? "示例：完全自绘入口模组" : "Sample: Custom Page Entry";
            out->mod_description = zh ? "点击直接进入第三层完全自绘页面，Esc 返回模组列表。" : "Opens directly into a 3rd-level custom page; Esc returns to mod list.";
            return 1;
        };
        regPage.get_tabs = [](const char* lang, CrimsonModTabList* out, void*) -> int {
            const bool zh = lang && std::strncmp(lang, "zho", 3) == 0;
            static CrimsonModTabDescriptor t{};
            t.key = "tab_standard";
            t.title = zh ? "通用" : "General";
            out->tabs = &t;
            out->tab_count = 1;
            return 1;
        };
        regPage.get_tab_content = fillShowcaseTab;
        regPage.on_setting_changed = onShowcaseSetting;
        regPage.on_button_clicked = onShowcaseButton;
        if (g_client.Api().register_mod(&regPage)) {
            CrimsonCustomPageOptions opts{};
            opts.struct_size = sizeof(opts);
            opts.flags = CRIMSON_PAGE_NO_TABBAR;
            opts.callbacks.on_render = [](const char*, const CrimsonCustomRenderContext* ctx, void*) {
                // 使用共享渲染回调绘制完全自绘入口页
                // Render the direct third-level custom entry page using the shared showcase canvas
                if (ctx) {
                    const char* mod_id = "sample_custom_page_mod";
                    const bool zh = ctx->lang_code && std::strncmp(ctx->lang_code, "zho", 3) == 0;
                    const float x = ctx->left + 20.0f;
                    const float w = std::min(760.0f, (ctx->right - ctx->left) - 60.0f);
                    const char* subTitlesEn[] = {"Controls", "Widgets & Theme"};
                    const char* subTitlesZh[] = {"嵌入式控件", "组件与配色"};
                    CrimsonTabBarDrawOptions tb{};
                    tb.struct_size = sizeof(tb);
                    tb.titles = zh ? subTitlesZh : subTitlesEn;
                    tb.tab_count = 2;
                    tb.active_index = s_showcase.subTab;
                    // 使用标准 32px 高度（21px 页签文字区 + 11px 底部指示线空间）
                    // Use the standard 32px height (21px tab label box + 11px bottom underline space)
                    g_client.Api().draw_tab_bar(x, ctx->top + 14.0f, x + w, ctx->top + 46.0f, &tb, &s_showcase.subTab);
                    // 限定可视区高度小于内容总高度，确保滚动条与滚轮、拖动及焦点自动跟随均可直接测试
                    // Cap viewport height below content height so scrollbar, wheel, thumb drag, and focus auto-scroll are directly testable
                    const float scrollTop = ctx->top + 68.0f;
                    const float viewportH = std::clamp((ctx->bottom - scrollTop) - 24.0f, 220.0f, 360.0f);
                    const float scrollBottom = scrollTop + viewportH;
                    const float contentH = (s_showcase.subTab == 0u && s_showcase.sectionExpanded) ? 620.0f : 320.0f;
                    CrimsonScrollbarDrawOptions sb{};
                    sb.struct_size = sizeof(sb);
                    sb.offset = s_showcase.scrollOffset;
                    sb.content_height = contentH;
                    sb.viewport_height = viewportH;
                    const bool inScroll = g_client.Api().begin_scroll_area(
                        x, scrollTop, x + w + 24.0f, scrollBottom, &sb, &s_showcase.scrollOffset) != 0;
                    const float yBase = scrollTop + 4.0f - s_showcase.scrollOffset;
                    CrimsonSectionHeaderDrawOptions sec{};
                    sec.struct_size = sizeof(sec);
                    sec.title = zh ? "可折叠分组（鼠标滚轮 & 拖动右侧滚动条 & 手柄上下导航自动滚动）"
                                   : "Collapsible Section (Wheel & Drag Scrollbar & Pad Auto-Scroll)";
                    sec.flags = CRIMSON_SECTION_HEADER_COLLAPSIBLE | (s_showcase.sectionExpanded ? CRIMSON_SECTION_HEADER_EXPANDED : 0u);
                    if (g_client.Api().draw_section_header(x, yBase, x + w, yBase + 46.0f, &sec) & CRIMSON_CONTROL_STATE_ACTIVATED) {
                        s_showcase.sectionExpanded = !s_showcase.sectionExpanded;
                    }
                    if (s_showcase.subTab == 0u && s_showcase.sectionExpanded) {
                        const char* keys[] = {"Showcase.Toggle", "Showcase.Slider", "Showcase.Number", "Showcase.Dropdown",
                                              "Showcase.Apply", "Showcase.Keybind", "Showcase.Text", "Showcase.Status"};
                        for (int i = 0; i < 8; ++i) {
                            const float rowTop = yBase + 54.0f + i * 58.0f;
                            const uint32_t st = g_client.Api().draw_control(mod_id, "tab_standard", keys[i], x, rowTop, x + w, rowTop + 53.0f, nullptr);
                            if ((st & CRIMSON_CONTROL_STATE_EXIT_DOWN) && i + 1 < 8) g_client.Api().focus_control(mod_id, "tab_standard", keys[i + 1]);
                            else if ((st & CRIMSON_CONTROL_STATE_EXIT_UP) && i > 0) g_client.Api().focus_control(mod_id, "tab_standard", keys[i - 1]);
                        }
                    } else if (s_showcase.subTab == 1u) {
                        CrimsonKeyguideDrawOptions kg{};
                        kg.struct_size = sizeof(kg);
                        kg.label = zh ? "按键按钮演示" : "Keyguide Button";
                        kg.keyboard_vk = 'F';
                        kg.gamepad_button = 0x1000u;
                        if (g_client.Api().draw_keyguide(x, yBase + 60.0f, x + 280.0f, yBase + 100.0f, &kg) & CRIMSON_CONTROL_STATE_ACTIVATED) ++s_showcase.buttonClicks;
                        CrimsonKeyguideDrawOptions kgIcon{};
                        kgIcon.struct_size = sizeof(kgIcon);
                        kgIcon.keyboard_vk = CRIMSON_KEY_HINT_PACK_VK2('Q', 'E');
                        kgIcon.gamepad_button = 0x0300u;
                        g_client.Api().draw_keyguide(x + 300.0f, yBase + 60.0f, x + 420.0f, yBase + 100.0f, &kgIcon);
                    }
                    if (inScroll) g_client.Api().end_scroll_area();
                    char scrollHint[192]{};
                    std::snprintf(scrollHint, sizeof(scrollHint),
                        zh ? "滚动容器演示：偏移 %.0f px，内容 %.0f px，可视区 %.0f px（滚轮、拖动右侧滑块、方向键自动滚动）"
                           : "Scroll Area: Offset %.0f px, Content %.0f px, Viewport %.0f px (Wheel, Thumb Drag, Auto-Scroll)",
                        s_showcase.scrollOffset, contentH, viewportH);
                    CrimsonSectionHeaderDrawOptions hintSec{};
                    hintSec.struct_size = sizeof(hintSec);
                    hintSec.title = scrollHint;
                    hintSec.flags = 0u;
                    g_client.Api().draw_section_header(x, scrollBottom + 8.0f, x + w, scrollBottom + 44.0f, &hintSec);
                }
            };
            s_customPageMod.SetModCustomPage("showcase_home", &opts);
        }

        CrimsonModRegistration regTab{};
        regTab.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION;
        regTab.struct_size = sizeof(regTab);
        regTab.mod_id = "sample_custom_tab_mod";
        regTab.fallback_name = "Sample Custom Tab Mod";
        regTab.mod_version = "2.0.0";
        regTab.mod_author = "Sample";
        regTab.get_mod_info = [](const char* lang, CrimsonModInfo* out, void*) -> int {
            const bool zh = lang && std::strncmp(lang, "zho", 3) == 0;
            out->mod_name = zh ? "示例：自绘设置页签模组" : "Sample: Custom Settings Tab";
            out->mod_description = zh ? "演示普通设置页签与自绘设置页签共存切换。" : "Demonstrates a standard settings tab alongside a custom-drawn settings tab.";
            return 1;
        };
        regTab.get_tabs = [](const char* lang, CrimsonModTabList* out, void*) -> int {
            const bool zh = lang && std::strncmp(lang, "zho", 3) == 0;
            static CrimsonModTabDescriptor tabs[2]{};
            tabs[0].key = "tab_standard";
            tabs[0].title = zh ? "标准页签" : "Standard Tab";
            tabs[1].key = "tab_canvas";
            tabs[1].title = zh ? "自绘页签" : "Custom Tab";
            out->tabs = tabs;
            out->tab_count = 2;
            return 1;
        };
        regTab.get_tab_content = fillShowcaseTab;
        regTab.on_setting_changed = onShowcaseSetting;
        regTab.on_button_clicked = onShowcaseButton;
        if (g_client.Api().register_mod(&regTab)) {
            CrimsonCustomPageOptions tabOpts{};
            tabOpts.struct_size = sizeof(tabOpts);
            tabOpts.flags = CRIMSON_PAGE_DEFAULT;
            tabOpts.callbacks.on_render = [](const char*, const CrimsonCustomRenderContext* ctx, void*) {
                if (!ctx) return;
                const bool zh = ctx->lang_code && std::strncmp(ctx->lang_code, "zho", 3) == 0;
                const float x = ctx->left + 20.0f;
                const float w = std::min(760.0f, (ctx->right - ctx->left) - 60.0f);
                CrimsonSectionHeaderDrawOptions sec{};
                sec.struct_size = sizeof(sec);
                sec.title = zh ? "自绘页签内的嵌入式控件" : "Embedded Controls in Custom Tab";
                g_client.Api().draw_section_header(x, ctx->top + 12.0f, x + w, ctx->top + 54.0f, &sec);
                g_client.Api().draw_control("sample_custom_tab_mod", "tab_standard", "Showcase.Toggle", x, ctx->top + 62.0f, x + w, ctx->top + 115.0f, nullptr);
                g_client.Api().draw_control("sample_custom_tab_mod", "tab_standard", "Showcase.Slider", x, ctx->top + 124.0f, x + w, ctx->top + 177.0f, nullptr);
                CrimsonKeyguideDrawOptions kg{};
                kg.struct_size = sizeof(kg);
                kg.label = zh ? "自绘页签按键" : "Custom Tab Keyguide";
                kg.keyboard_vk = 'R';
                kg.gamepad_button = 0x8000u;
                g_client.Api().draw_keyguide(x, ctx->top + 190.0f, x + 260.0f, ctx->top + 230.0f, &kg);
            };
            s_customTabMod.SetTabCustomPage("tab_canvas", &tabOpts);
        }
    }

    return 0;
}

} // namespace

extern "C" {

// 显式卸载前在 DllMain 外停止线程并注销；宿主持有回调模块，不能依赖 DLL 分离通知触发注销。
// Stop the worker and unregister outside DllMain before explicit unloading; host callback retention prevents relying on DLL detach to unregister.
__declspec(dllexport) int SampleMod_Shutdown() {
    if (g_stop_event) SetEvent(g_stop_event);
    if (g_reg_thread) {
        if (WaitForSingleObject(g_reg_thread, INFINITE) != WAIT_OBJECT_0) return 0;
        CloseHandle(g_reg_thread);
        g_reg_thread = nullptr;
    }
    if (g_stop_event) {
        CloseHandle(g_stop_event);
        g_stop_event = nullptr;
    }
    g_mod.Unregister();
    if (g_client.Api().unregister_mod) {
        g_client.Api().unregister_mod("sample_custom_page_mod");
        g_client.Api().unregister_mod("sample_custom_tab_mod");
    }
    g_dialog_demo.handle = 0;
    g_input_demo.handle = 0;
    g_dynamic_3d_preview.image.Release();
    g_dynamic_3d_preview.pipPlasma.Release();
    g_dynamic_3d_preview.pipTunnel.Release();
    g_dynamic_3d_preview.pixels.clear();
    g_dynamic_3d_preview.pipPlasmaPixels.clear();
    g_dynamic_3d_preview.pipTunnelPixels.clear();
    return 1;
}

// 导出给测试进程：获取最近保存快照中的字体，返回当前线程持有的字符串副本。
// Exported for the test harness: retrieve the last saved font as a string copy owned by the calling thread.
__declspec(dllexport) const char* SampleMod_GetSavedFont() {
    static thread_local std::string saved;
    std::lock_guard<std::mutex> lock(g_demo_font_mutex);
    saved = g_saved_demo_font;
    return saved.c_str();
}

// 导出给测试进程：读取模组内部状态，返回值为保存回调触发次数
// Exported for the test harness: read internal mod state; the return value is the save-callback count
__declspec(dllexport) int SampleMod_GetLastState(bool* out_enabled, float* out_opacity, int* out_style, int* out_reset_count) {
    if (out_enabled) *out_enabled = g_demo_enabled;
    if (out_opacity) *out_opacity = g_demo_opacity;
    if (out_style) *out_style = g_demo_style;
    if (out_reset_count) *out_reset_count = g_reset_clicked_count;
    return g_save_called_count;
}

// 导出给测试进程：读取已注册回调的触发次数
// Exported for the test harness: read the hit counts of the registered callbacks
__declspec(dllexport) void SampleMod_GetExtraCounts(int* out_btn_handler, int* out_act_handler) {
    if (out_btn_handler) *out_btn_handler = g_button_handler_count;
    if (out_act_handler) *out_act_handler = g_activated_handler_count;
}

// 导出给测试进程：读取新生命周期回调计数（全量配置保存、自绘行、第三层自绘页面与叠加层）
// Exported for the test harness: read new lifecycle callback hit counts (bulk config save, custom row, 3rd page & overlay)
__declspec(dllexport) void SampleMod_GetLifecycleCounts(
    int* out_saved_entries, int* out_custom_row_enter, int* out_custom_row_render,
    int* out_custom_page_enter, int* out_custom_page_render, int* out_overlay_render) {
    if (out_saved_entries) *out_saved_entries = g_saved_entries_count;
    if (out_custom_row_enter) *out_custom_row_enter = g_custom_row_enter_count;
    if (out_custom_row_render) *out_custom_row_render = g_custom_row_render_count;
    if (out_custom_page_enter) *out_custom_page_enter = g_custom_page_enter_count;
    if (out_custom_page_render) *out_custom_page_render = g_custom_page_render_count;
    if (out_overlay_render) *out_overlay_render = g_overlay_render_count;
}

} // extern "C"

// DLL 入口：附加时启动注册线程；显式卸载必须先调用 SampleMod_Shutdown，避免在加载器锁内等待线程或调用宿主。
// DLL entry: start the registration worker on attach; explicit unloading must call SampleMod_Shutdown first to avoid waiting or calling the host under the loader lock.
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        // 本 DLL 不需要线程级通知，禁用以减少开销
        // No thread-level notifications are needed; disable them to reduce overhead
        DisableThreadLibraryCalls(module);
        g_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (g_stop_event) {
            g_reg_thread = CreateThread(nullptr, 0, RegisterWorker, nullptr, 0, nullptr);
        }
    } else if (reason == DLL_PROCESS_DETACH && !reserved) {
        // 正常显式卸载已在 Shutdown 中清理，此处只释放初始化失败时可能遗留的句柄。
        // Normal explicit unloading is cleaned up in Shutdown; only handles left by failed initialization are released here.
        if (g_stop_event) SetEvent(g_stop_event);
        if (g_reg_thread) CloseHandle(g_reg_thread);
        if (g_stop_event) CloseHandle(g_stop_event);
    }
    return TRUE;
}
