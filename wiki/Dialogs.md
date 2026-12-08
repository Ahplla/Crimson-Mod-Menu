# Dialogs

Dialogs present a message and two choices independently of whether the settings menu is open. A mod can request a dialog from a worker and receive the result on the render thread.

## show_dialog

show_dialog takes mod_id and a CrimsonDialogOptions pointer. It returns a CrimsonDialogHandle. A positive handle identifies an accepted request; 0 indicates an invalid owner, an empty message, or exhausted dialog capacity.

The host supports up to 64 outstanding requests and pending results in total. Requests are presented in queue order.

| CrimsonDialogOptions field | Meaning |
| --- | --- |
| title | Optional dialog title |
| message | Required populated message |
| yes_text | Optional affirmative button label |
| no_text | Optional alternative button label |
| yes_hold_ms | Hold duration for the affirmative button, in milliseconds |
| no_hold_ms | Hold duration for the alternative button, in milliseconds |
| on_result | CrimsonDialogResultFn callback |
| user_data | State passed to the result callback |

Strings are copied when the request is accepted. Keep the callback and user_data valid until completion or owner cleanup. Empty button labels use the host's localized labels.

## Hold behavior & results

A duration of zero selects ordinary click behavior. A positive duration requires holding the corresponding action for that many milliseconds. Keyboard, mouse, and gamepad input support this behavior. Esc and controller B use the alternative button's duration.

CrimsonDialogResultFn receives dialog, result, and user_data. The host dispatches the result once on the render thread while the owner remains registered.

| Result | Value | Meaning |
| --- | --- | --- |
| CRIMSON_DIALOG_YES | 1 | Affirmative choice |
| CRIMSON_DIALOG_NO | 2 | Alternative choice |
| CRIMSON_DIALOG_CANCELLED | 3 | Programmatic cancellation |

Keep the result callback brief. Copy the decision into mod state or queue longer work for a worker.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Open a confirmation dialog requiring a 1000 ms hold on Confirm.
CrimsonDialogHandle ConfirmReplaceProfile(crimson::App& app) {
    return app.ShowDialog(
        "Replace Profile",
        "Hold Confirm to overwrite the active profile.",
        [&app](CrimsonDialogResult result) {
            if (result == CRIMSON_DIALOG_YES) {
                app.Toast("Profile replaced.");
            }
        },
        "Replace",
        "Keep",
        1000,
        0);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static void OnReplaceResultLegacy(CrimsonDialogHandle, CrimsonDialogResult res, void* user) {
    auto* mod = static_cast<crimson::Mod*>(user);
    if (res == CRIMSON_DIALOG_YES && mod) {
        mod->ShowToast("Profile replaced.");
    }
}

CrimsonDialogHandle ConfirmReplaceProfileLegacy(crimson::Mod& mod) {
    CrimsonDialogOptions opts{};
    opts.title = "Replace Profile";
    opts.message = "Hold Confirm to overwrite the active profile.";
    opts.yes_text = "Replace";
    opts.no_text = "Keep";
    opts.yes_hold_ms = 1000;
    opts.on_result = &OnReplaceResultLegacy;
    opts.user_data = &mod;
    return mod.ShowDialog(opts);
}
```

#### C API

```c
static void OnReplaceResultC(CrimsonDialogHandle dlg, CrimsonDialogResult res, void* user) {
    (void)dlg; (void)user;
    if (res == CRIMSON_DIALOG_YES) {
        // Apply confirmation.
    }
}

CrimsonDialogHandle ConfirmReplaceProfileC(const CrimsonModMenuApiV1* api) {
    if (!api || !api->show_dialog) return 0;
    CrimsonDialogOptions opts = {0};
    opts.title = "Replace Profile";
    opts.message = "Hold Confirm to overwrite the active profile.";
    opts.yes_text = "Replace";
    opts.no_text = "Keep";
    opts.yes_hold_ms = 1000;
    opts.on_result = OnReplaceResultC;
    return api->show_dialog("example_mod", &opts);
}
```

<!-- sdk-tabs:end -->

## close_dialog

close_dialog accepts mod_id and dialog. It returns 1 when an outstanding request belonging to that owner is cancelled, otherwise 0. Cancellation queues CRIMSON_DIALOG_CANCELLED for render thread delivery.

Removing a mod also clears its dialog requests and queued results. Complete callback dependent cleanup while the owner remains registered.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Cancel an active or queued dialog cleanly when a task times out.
void CancelPendingDialog(crimson::App& app, CrimsonDialogHandle handle) {
    if (handle != 0) {
        app.CloseDialog(handle);
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void CancelPendingDialogLegacy(crimson::Mod& mod, CrimsonDialogHandle handle) {
    if (handle != 0) {
        mod.CloseDialog(handle);
    }
}
```

#### C API

```c
void CancelPendingDialogC(const CrimsonModMenuApiV1* api, CrimsonDialogHandle handle) {
    if (api && api->close_dialog && handle != 0) {
        api->close_dialog("example_mod", handle);
    }
}
```

<!-- sdk-tabs:end -->

## show_knowledge_popup

show_knowledge_popup presents a knowledge entry in the game's knowledge information panel: an optional large image, a small category caption, a yellow title and a beige body paragraph, closed by a single dismissal keyguide. It takes mod_id and a CrimsonKnowledgePopup pointer and returns a CrimsonDialogHandle with the same meaning as show_dialog.

Knowledge popups share the dialog queue with show_dialog, so the two together hold up to 64 outstanding requests and pending results. They also share result delivery: the callback runs once on the render thread while the owner stays registered.

| CrimsonKnowledgePopup field | Meaning |
| --- | --- |
| category | Optional caption above the title |
| title | Required yellow title |
| message | Required body text |
| close_text | Optional label for the dismissal keyguide |
| image | Optional image descriptor |
| on_result | CrimsonDialogResultFn callback |
| user_data | State passed to the result callback |

Strings and image pixels are copied when the request is accepted, so the caller may release both immediately. Dismissal reports CRIMSON_DIALOG_NO, and close_dialog reports CRIMSON_DIALOG_CANCELLED.

### Popup images

A knowledge image is raw RGBA8, not a texture or a file path. CrimsonKnowledgePopupImage carries width, height, stride_bytes, pixels_rgba8 and byte_count, and requires struct_size equal to its own size. Width and height are 1 to CRIMSON_KNOWLEDGE_IMAGE_MAX_EDGE, which is 512. A rejected image rejects the whole request, so a mod that ships a malformed buffer should fall back to a popup without an image.

The host fits the image inside the panel's 330 pixel slot while keeping its aspect ratio and fades the top and bottom ten pixels, which matches how the game presents its own knowledge art. Behind the slot the host draws the same ink wash, noise circle and thin noise rules the game uses.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Show a codex style knowledge popup with an optional RGBA8 illustration.
CrimsonDialogHandle ShowGuidePopup(crimson::App& app, const std::vector<uint8_t>& rgba128) {
    CrimsonKnowledgePopupImage img{};
    img.struct_size = sizeof(img);
    img.width = 128;
    img.height = 128;
    img.stride_bytes = 128 * 4;
    img.pixels_rgba8 = rgba128.data();
    img.byte_count = static_cast<uint32_t>(rgba128.size());

    return app.ShowKnowledgePopup(
        "Field Guide",
        "Managed Hook Safety",
        "Managed hooks chain safely across independent mods.",
        {},
        "Close",
        rgba128.empty() ? nullptr : &img);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
CrimsonDialogHandle ShowGuidePopupLegacy(crimson::Mod& mod) {
    CrimsonKnowledgePopup popup{};
    popup.struct_size = sizeof(popup);
    popup.category = "Field Guide";
    popup.title = "Managed Hook Safety";
    popup.message = "Managed hooks chain safely across independent mods.";
    popup.close_text = "Close";
    return mod.ShowKnowledgePopup(popup);
}
```

#### C API

```c
CrimsonDialogHandle ShowGuidePopupC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, show_knowledge_popup)) return 0;
    CrimsonKnowledgePopup popup = {0};
    popup.struct_size = sizeof(popup);
    popup.category = "Field Guide";
    popup.title = "Managed Hook Safety";
    popup.message = "Managed hooks chain safely across independent mods.";
    popup.close_text = "Close";
    return api->show_knowledge_popup("example_mod", &popup);
}
```

<!-- sdk-tabs:end -->

## Choosing a dialog API

Use a BUTTON item's confirm_message for confirmation attached to a settings action. Use show_dialog for requests triggered elsewhere, such as a background operation finishing or a mod shortcut opening a choice. Use show_knowledge_popup for lore, codex entries and item descriptions framed as the game's own knowledge panel.

## Single line and multiline input

ShowInputDialog and ShowMultilineInputDialog take a CrimsonInputDialogOptions descriptor on a registered mod. Both return a nonzero CrimsonDialogHandle when accepted, or zero for an invalid descriptor, an unavailable owner, a disabled mod, a full dialog queue or an older host without the capability. These operations share API version 1 and registration ABI version 1 with other menu features.

| Field | Meaning |
| --- | --- |
| struct_size | Set to sizeof(CrimsonInputDialogOptions) |
| title | Required, nonempty UTF-8 title |
| initial_text | Optional UTF-8 initial value, copied before the call returns |
| max_bytes | UTF-8 byte limit excluding the terminator, from 1 through 131072; zero selects 128 for single line and 4096 for multiline |
| reserved | Set to zero |
| on_result | Optional CrimsonInputDialogResultFn callback |
| user_data | Mod-owned state retained until callback completion or unregister |

The editor normalizes line endings. A single line replaces newlines with spaces; multiline retains newlines. Tabs become spaces, unsupported control characters and invalid UTF-8 are removed, and oversized input is truncated at complete character boundaries. An empty confirmed value is valid.

The result callback receives dialog, result, text and user_data on the render thread. CRIMSON_DIALOG_YES supplies accepted UTF-8 text. CRIMSON_DIALOG_NO represents player cancellation and supplies a null text pointer.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Prompt for multiline notes with owned std::string delivery in Latest C++ SDK.
CrimsonDialogHandle EditNotePrompt(crimson::App& app, const std::string& initial) {
    return app.ShowInputDialog(
        "Edit Note",
        initial.c_str(),
        [&app](CrimsonDialogResult res, const std::string& accepted) {
            if (res == CRIMSON_DIALOG_YES) {
                app.LogInfo(accepted.c_str(), "notes");
            }
        },
        4096,
        true);
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
static void OnInputDoneLegacy(CrimsonDialogHandle, CrimsonDialogResult res, const char* text, void*) {
    if (res == CRIMSON_DIALOG_YES && text) {
        // Copy text before returning; the pointer expires after the callback returns.
    }
}

CrimsonDialogHandle EditNotePromptLegacy(crimson::Mod& mod, const char* initial) {
    CrimsonInputDialogOptions opts{};
    opts.struct_size = sizeof(opts);
    opts.title = "Edit Note";
    opts.initial_text = initial;
    opts.max_bytes = 4096;
    opts.on_result = &OnInputDoneLegacy;
    return mod.ShowMultilineInputDialog(opts);
}
```

#### C API

```c
static void OnInputDoneC(CrimsonDialogHandle dlg, CrimsonDialogResult res, const char* text, void* user) {
    (void)dlg; (void)user;
    if (res == CRIMSON_DIALOG_YES && text) {
        // Copy accepted UTF-8 text immediately.
    }
}

CrimsonDialogHandle EditNotePromptC(const CrimsonModMenuApiV1* api, const char* initial) {
    if (!api || !CRIMSON_API_HAS(*api, show_multiline_input_dialog)) return 0;
    CrimsonInputDialogOptions opts = {0};
    opts.struct_size = sizeof(opts);
    opts.title = "Edit Note";
    opts.initial_text = initial;
    opts.max_bytes = 4096;
    opts.on_result = OnInputDoneC;
    return api->show_multiline_input_dialog("example_mod", &opts);
}
```

<!-- sdk-tabs:end -->

The dialog collects text. Keep file writes on a worker, send owned copies to that worker and report persistence failures. Stop producers before unregistering outside callbacks. Unregister waits for an active dialog result callback, so the callback must never wait for a worker that is unregistering. See [Safety](Safety.md) and [Configuration](Configuration.md).
