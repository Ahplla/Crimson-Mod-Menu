// 纯 C 调用方直接取得完整函数表，验证公开 ABI 无需 C++ 或逐符号解析。
// A pure C consumer acquires the complete table without C++ or per-symbol resolution.
#include "crimson_mod_menu_api.h"
#include <string.h>

static void CConsumerHotkey(const CrimsonHotkeyEvent* event, void* user_data) {
    (void)event;
    (void)user_data;
}

int TestApiFromC(void) {
    CrimsonTextEditorResult editor_result = CRIMSON_EDITOR_CHANGED;
    CrimsonItemPresentation presentation = CRIMSON_PRESENTATION_ACTION_ROW;
    if (editor_result != 1 || presentation != 1) return 1;
    CrimsonModSettingItem restart_item = {0};
    restart_item.requires_restart = 1;
    if (sizeof(restart_item) != 240 || restart_item.reserved[0] != 1 || restart_item.reserved[1] != 0) return 1;
    CrimsonModMenuApiV1 api = {0};
    CrimsonModRegistration reg = {0};
    CrimsonHotkeyListener listener = {0};
    const char* bindings[] = {"F6", "Gamepad:A"};
    CrimsonTextEditorHandle editor;
    char text[32] = {0};
    if (!CrimsonModMenu_GetApi(1, &api, sizeof(api))) return 1;
    if (!CRIMSON_API_HAS(api, get_overlay_backend) ||
        api.get_overlay_backend() != CRIMSON_OVERLAY_BACKEND_UNKNOWN) return 1;
    if (!CRIMSON_API_HAS(api,ui_sound_event_name) || !api.ui_sound_event_name(CRIMSON_SOUND_CONFIRM) ||
        !api.play_ui_sound(CRIMSON_SOUND_SILENT,1.0f)) return 1;
    reg.abi_version = 1;
    reg.struct_size = sizeof(reg);
    reg.mod_id = "api_c_consumer";
    if (!api.register_mod(&reg)) return 1;
    {
        CrimsonInputDialogOptions options = {0};
        CrimsonDialogHandle handle;
        options.struct_size = sizeof(options);
        options.title = "C input";
        options.initial_text = "Line 1\nLine 2";
        if (!CRIMSON_API_HAS(api,show_input_dialog) || !CRIMSON_API_HAS(api,show_multiline_input_dialog) ||
            !CRIMSON_API_HAS(api,open_custom_page_ex)) return 1;
        handle = api.show_input_dialog(reg.mod_id,&options);
        if (!handle || !api.close_dialog(reg.mod_id,handle)) return 1;
        handle = api.show_multiline_input_dialog(reg.mod_id,&options);
        if (!handle || !api.close_dialog(reg.mod_id,handle)) return 1;
    }
    // 纯 C 调用方可设置图表并推送采样；布局固定为 32 与 48 字节。
    // A pure C consumer can set a chart and push samples; the layouts are fixed at 32 and 48 bytes.
    {
        const float samples[2] = {1.0f, 2.0f};
        CrimsonChartSeries series = {0};
        CrimsonChart chart = {0};
        if (sizeof(CrimsonChartSeries) != 32 || sizeof(CrimsonChart) != 48) return 1;
        series.label = "c";
        series.values = samples;
        series.value_count = 2;
        chart.struct_size = sizeof(chart);
        chart.kind = CRIMSON_CHART_LINE;
        chart.series = &series;
        chart.series_count = 1;
        if (!api.set_item_chart(reg.mod_id, "tab", "chart", &chart) ||
            !api.push_chart_sample(reg.mod_id, "tab", "chart", 0, 3.0f) ||
            api.push_chart_sample(reg.mod_id, "tab", "chart", 1, 3.0f) ||
            !api.set_item_chart(reg.mod_id, "tab", "chart", 0)) return 1;
    }
    {
        CrimsonToast toast = CrimsonToastDefaults();
        CrimsonToastHandle handle;
        toast.message = "C API Toast";
        if (toast.fade_in_ms != 500 || toast.fade_out_ms != 500 || !CRIMSON_API_HAS(api,show_toast)) return 1;
        handle = api.show_toast(reg.mod_id,&toast);
        if (!handle || !api.update_toast(reg.mod_id,handle,&toast) || !api.cancel_toast(reg.mod_id,handle)) return 1;
        handle = api.show_toast(reg.mod_id,&toast);
        if (!handle || !api.dismiss_toast(reg.mod_id,handle)) return 1;
        // 事件通知沿用同一描述结构，接受可选标题与多行正文，未知样式仍拒绝。
        // Event notifications share the descriptor, accept optional titles and multiline bodies, and reject unknown styles.
        // 扩展结构新增可选副标题，旧版 40 字节声明继续可用。
        // The extended structure adds an optional subtitle, while the previous 40-byte declaration stays valid.
        if (CRIMSON_TOAST_EVENT != 2 || CRIMSON_TOAST_BYTES_V1 != 40 || sizeof(CrimsonToast) != 48) return 1;
        if (toast.subtitle != 0) return 1;
        toast.style = CRIMSON_TOAST_EVENT;
        toast.title = "Operation";
        toast.subtitle = "Optional subtitle";
        toast.message = "First instruction\nSecond instruction";
        handle = api.show_toast(reg.mod_id,&toast);
        if (!handle) return 1;
        if (!api.cancel_toast(reg.mod_id,handle)) return 1;
        toast.struct_size = CRIMSON_TOAST_BYTES_V1;
        handle = api.show_toast(reg.mod_id,&toast);
        if (!handle) return 1;
        toast.struct_size = sizeof(CrimsonToast);
        toast.style = CRIMSON_TOAST_EVENT + 1;
        if (api.show_toast(reg.mod_id,&toast) || api.update_toast(reg.mod_id,handle,&toast)) return 1;
        toast.style = CRIMSON_TOAST_EVENT;
        toast.title = 0;
        toast.subtitle = 0;
        if (!api.update_toast(reg.mod_id,handle,&toast) || !api.cancel_toast(reg.mod_id,handle)) return 1;
    }
    if (!api.set_discard_callback(reg.mod_id, 0, 0) || api.is_mod_enabled(reg.mod_id) != 1 ||
        !api.set_enabled_listener(reg.mod_id, 0, 0, CRIMSON_MOD_ENABLE_DEFAULT)) return 1;
    listener.struct_size = sizeof(listener);
    listener.bindings = bindings;
    listener.binding_count = 2;
    listener.on_triggered = &CConsumerHotkey;
    listener.enabled = 1;
    if (!api.set_hotkey_listener(reg.mod_id, "hotkey", &listener) ||
        !api.set_hotkey_enabled(reg.mod_id, "hotkey", 0) ||
        !api.set_hotkey_listener(reg.mod_id, "hotkey", 0) || !api.unregister_mod(reg.mod_id)) return 1;
    editor = api.create_text_editor("C ABI", 64, 0);
    if (!editor || api.get_text_editor_text(editor, text, sizeof(text)) != 6) return 1;
    if (strcmp(text, "C ABI") != 0) return 1;
    api.destroy_text_editor(editor);
    return api.get_text_editor_text(editor, text, sizeof(text)) != 0;
}
