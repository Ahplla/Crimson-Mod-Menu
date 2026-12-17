# Text Drawing and Editors

Use submit_draw_commands for labels and informational text. Use a text editor for selectable, editable content within a custom menu page or row. A 1.1.0 integration reaches the same commands through draw_text_utf8, draw_text_wide or crimson::Client::DrawOverlayText, which are deprecated but still callable.

## Text drawing

Supply the text, bounds and optional CrimsonDrawTextParams in a text command. A positive result indicates a successful drawing request.

| CrimsonDrawTextParams field | Meaning |
| --- | --- |
| font_size | Requested size; values at or below zero use 18 |
| color | Optional CrimsonColorRGBA pointer; null uses white |
| shadowed | 1 enables a shadow, 0 disables it |
| text_alignment | 0 leading, 1 centered, 2 trailing |
| paragraph_alignment | 0 top, 1 centered, 2 bottom |
| custom_font_family | Optional wide family name; null follows the game font |

Use [Fonts](Fonts.md) when applying a font picker choice or working directly with game font collections.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Draw shadowed gold header text using the active game font policy.
void DrawGoldHeader(crimson::App& app) {
    CrimsonColorRGBA gold = {235, 210, 145, 255};
    CrimsonDrawTextParams params{};
    params.font_size = 20.0f;
    params.color = &gold;
    params.shadowed = 1;
    params.text_alignment = 1;
    params.paragraph_alignment = 1;
    app.Client().Text("Custom Page Ready", 40.0f, 40.0f, 320.0f, 44.0f, &params);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void DrawGoldHeaderLegacy(crimson::Client& client) {
    CrimsonColorRGBA gold = {235, 210, 145, 255};
    CrimsonDrawTextParams params{};
    params.font_size = 20.0f;
    params.color = &gold;
    params.shadowed = 1;
    params.text_alignment = 1;
    params.paragraph_alignment = 1;
    client.Text("Custom Page Ready", 40.0f, 40.0f, 320.0f, 44.0f, &params);
}
```

#### C API

```c
void DrawGoldHeaderC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, submit_draw_commands)) return;
    CrimsonColorRGBA gold = {235, 210, 145, 255};
    CrimsonDrawTextParams params = {0};
    params.font_size = 20.0f;
    params.color = &gold;
    params.shadowed = 1;
    params.text_alignment = 1;
    params.paragraph_alignment = 1;
    CrimsonDrawCommand command = {0};
    command.kind = CRIMSON_DRAW_TEXT_UTF8;
    command.utf8 = "Custom Page Ready";
    command.left = 40; command.top = 40; command.right = 360; command.bottom = 84;
    command.text_style = &params;
    api->submit_draw_commands(&command, 1);
}
```

<!-- sdk-tabs:end -->

### Older text drawing calls

A 1.1.0 source draws the same line by naming a Direct2D target. That pointer is deprecated: a command layer receives a null d2d1_render_target, and the C++ wrapper below ignores the argument and submits the same text command. Only the raw table slot is retired, so a C integration has to move to submit_draw_commands. The latest C++ SDK has no render-target overload at all, so this section keeps the two shapes that do exist, the 1.1.0 C++ call and the retired table slot; new work uses the command form shown above.

```cpp
// 1.1.0 C++ source, unchanged. The target argument is deprecated and may be null.
void DrawGoldHeaderWithTarget(crimson::Client& client, void* d2d_target,
                              const CrimsonDrawTextParams& params) {
    client.DrawOverlayText(d2d_target, "Custom Page Ready",
                           40.0f, 40.0f, 320.0f, 44.0f, &params);
}
```

```c
// 1.1.0 C source. draw_text_utf8 is a retired slot: the check passes, the call returns zero.
if (CRIMSON_API_HAS(*api, draw_text_utf8)) {
    api->draw_text_utf8(d2d_target, "Custom Page Ready",
                        40.0f, 40.0f, 320.0f, 44.0f, &params);
}
```

## Editor operations & lifecycle

All editor operations run on the host render callback thread. Interactive focus is available within custom pages and rows. draw_editor draws only inside a draw callback and reports 0 outside one.

| Function | Parameters | Result |
| --- | --- | --- |
| create_text_editor | initial_utf8, max_bytes, multiline | CrimsonTextEditorHandle, with 0 indicating failure |
| destroy_text_editor | editor | Releases the handle |
| default_text_editor_style | style | Fills a CrimsonTextEditorStyle descriptor |
| draw_text_editor | editor, d2d1_render_target, x, y, width, height, style | Retired. Returns zero and logs once per process. Use draw_editor |
| draw_editor | editor, x, y, width, height, style | Bitmask of CrimsonTextEditorResult |
| get_text_editor_text | editor, buffer, capacity | Required UTF 8 byte count including terminator, or 0 |
| set_text_editor_text | editor, text_utf8 | 1 when accepted, otherwise 0 |
| focus_text_editor | editor | 1 when focus is requested, otherwise 0 |

| Edit result flag | Value | Meaning |
| --- | --- | --- |
| CRIMSON_EDITOR_CHANGED | 1 | Text changed |
| CRIMSON_EDITOR_COMMITTED | 2 | The user confirmed the edit |
| CRIMSON_EDITOR_CANCELLED | 4 | The edit was cancelled and previous focus text restored |
| CRIMSON_EDITOR_FOCUSED | 8 | The editor currently has focus |

| CrimsonTextEditorStyle field | Default | Purpose |
| --- | --- | --- |
| font_family | Null | Follow game font; a family name selects that font |
| font_size | 24 | Text size |
| padding | 12 | Inner spacing |
| border_width | 1 | Border thickness |
| text_color | RGBA 200, 200, 200, 255 | Text |
| background_color | RGBA 53, 53, 53, 255 | Field background |
| border_color | RGBA 83, 83, 83, 255 | Field border |
| selection_color | RGBA 241, 148, 8, 89 | Selection highlight |
| caret_color | RGBA 241, 148, 8, 255 | Text cursor |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Manage an RAII crimson::TextEditor inside an App custom page.
void OpenNoteEditorPage(crimson::App& app, std::string& savedNote) {
    auto editor = std::make_shared<std::unique_ptr<crimson::TextEditor>>();
    app.OpenPage(
        "note_editor",
        [&app, editor](const CrimsonCustomRenderContext& ctx) {
            if (!*editor) {
                *editor = std::make_unique<crimson::TextEditor>(app.Client(), "Initial note", 2048, true);
                (*editor)->Focus();
            }
            CrimsonTextEditorStyle style = crimson::TextEditor::DefaultStyle(app.Client());
            const uint32_t state = (*editor)->Draw(ctx.left + 24.0f, ctx.top + 64.0f,
                (ctx.right - ctx.left) - 48.0f, 180.0f,
                &style);
            if (state & CRIMSON_EDITOR_COMMITTED) {
                app.ClosePage();
            }
        },
        {},
        {},
        [editor, &savedNote]() {
            if (*editor) {
                savedNote = (*editor)->GetText();
                editor->reset();
            }
        });
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
// Legacy 1.1.0 SDK provides the same crimson::TextEditor RAII class taking crimson::Client.
// An unchanged 1.1.0 source passes ctx.d2d1_render_target as the first argument; that overload is
// deprecated and ignores the pointer, so both spellings submit the same draw_editor call.
void RenderLegacyEditor(crimson::Client& client, crimson::TextEditor& editor, const CrimsonCustomRenderContext& ctx) {
    const uint32_t state = editor.Draw(ctx.left + 24.0f, ctx.top + 64.0f,
        360.0f, 44.0f);
    if (state & CRIMSON_EDITOR_COMMITTED) {
        const std::string accepted = editor.GetText();
        (void)accepted;
    }
    (void)client;
}
```

#### C API

```c
// Create, draw, read with two-pass sizing, and destroy a C editor handle.
// A 1.1.0 C source calls draw_text_editor(ed, d2d_target, ...) instead; that slot is retired and
// returns zero, so the editor would never draw. Use draw_editor.
void DrawAndDestroyEditorC(const CrimsonModMenuApiV1* api, char* out_buf, uint32_t out_cap) {
    if (!api || !CRIMSON_API_HAS(*api, create_text_editor)) return;
    CrimsonTextEditorHandle ed = api->create_text_editor("Note", 1024, 0);
    if (!ed) return;
    api->focus_text_editor(ed);
    uint32_t flags = api->draw_editor(ed, 60.0f, 120.0f, 400.0f, 48.0f, NULL);
    if ((flags & CRIMSON_EDITOR_COMMITTED) && out_buf && out_cap > 0) {
        uint32_t required = api->get_text_editor_text(ed, NULL, 0);
        if (required > 0 && required <= out_cap) {
            api->get_text_editor_text(ed, out_buf, out_cap);
        }
    }
    api->destroy_text_editor(ed);
}
```

<!-- sdk-tabs:end -->

## Editing features

Editors support selection, clipboard operations, undo, redo, word navigation, line navigation, mouse selection, and scrolling. Single line confirmation uses Enter or Tab; multiline confirmation uses Ctrl+Enter. The host supplies input method composition and candidate handling, and shrinks the available page region when the virtual keyboard opens.
