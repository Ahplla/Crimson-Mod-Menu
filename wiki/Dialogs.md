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

## Hold behavior

A duration of zero selects ordinary click behavior. A positive duration requires holding the corresponding action for that many milliseconds. Keyboard, mouse, and gamepad input support this behavior. Esc and controller B use the alternative button's duration.

For example, an operation that replaces a saved profile can use yes_text Replace, no_text Keep, yes_hold_ms 1000, and no_hold_ms 0.

## Results

CrimsonDialogResultFn receives dialog, result, and user_data. The host dispatches the result once on the render thread while the owner remains registered.

| Result | Value | Meaning |
| --- | --- | --- |
| CRIMSON_DIALOG_YES | 1 | Affirmative choice |
| CRIMSON_DIALOG_NO | 2 | Alternative choice |
| CRIMSON_DIALOG_CANCELLED | 3 | Programmatic cancellation |

Keep the result callback brief. Copy the decision into mod state or queue longer work for a worker.

## close_dialog

close_dialog accepts mod_id and dialog. It returns 1 when an outstanding request belonging to that owner is cancelled, otherwise 0. Cancellation queues CRIMSON_DIALOG_CANCELLED for render thread delivery.

Removing a mod also clears its dialog requests and queued results. Complete callback dependent cleanup while the owner remains registered.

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

## Popup images

A knowledge image is raw RGBA8, not a texture or a file path. CrimsonKnowledgePopupImage carries width, height, stride_bytes, pixels_rgba8 and byte_count, and requires struct_size equal to its own size. Width and height are 1 to CRIMSON_KNOWLEDGE_IMAGE_MAX_EDGE, which is 512. A rejected image rejects the whole request, so a mod that ships a malformed buffer should fall back to a popup without an image.

The host fits the image inside the panel's 330 pixel slot while keeping its aspect ratio and fades the top and bottom ten pixels, which matches how the game presents its own knowledge art. A square image fills the slot; a wide or tall image leaves space above and below or left and right.

Behind the slot the host draws the same ink wash, noise circle and two thin noise rules the game uses, so a mod image sits on the native frame instead of bare background. Nothing extra is required from the mod: pass the pixels and the decoration follows. Popups without an image skip that decoration and shrink to the text.

An image only exists while its popup is open; the host releases it after the popup fades out. Rebuilding the same pixels for a repeated call is unnecessary work, so keep the buffer in mod state and pass it again while the entry can be reopened.

## Choosing a dialog API

Use a BUTTON item's confirm_message for confirmation attached to a settings action. Use show_dialog for requests triggered elsewhere, such as a background operation finishing or a mod shortcut opening a choice. Use show_knowledge_popup for lore, codex entries and item descriptions that should read like the game's own knowledge panel rather than a yes or no prompt.

See [Examples](Examples.md) for a dialog with hold confirmation and an owned result flag.

## Single line and multiline input

show_input_dialog and show_multiline_input_dialog accept a registered mod_id and a CrimsonInputDialogOptions pointer. Both return a nonzero CrimsonDialogHandle when accepted, or zero for an invalid descriptor, an unavailable owner, a disabled mod or a full dialog queue. Check CRIMSON_API_HAS for each operation. These members share API version 1 and registration ABI version 1 with other menu features.

| Field | Meaning |
| --- | --- |
| struct_size | Set to sizeof(CrimsonInputDialogOptions) |
| title | Required, nonempty UTF-8 title |
| initial_text | Optional UTF-8 initial value, copied before the call returns |
| max_bytes | UTF-8 byte limit excluding the terminator, from 1 through 131072; zero selects 128 for single line and 4096 for multiline |
| reserved | Set to zero |
| on_result | Optional CrimsonInputDialogResultFn callback |
| user_data | Mod-owned state retained until callback completion or unregister |

The editor normalizes line endings. A single line replaces newlines with spaces; multiline retains newlines. Tabs become spaces, unsupported control characters and invalid UTF-8 are removed, and oversized input is truncated at complete character boundaries. The same limit applies to initial text, typing and pasted content. An empty confirmed value is valid.

The dialog opens independently of the menu and shares its bounded queue with other dialogs. It supports keyboard editing, selection, clipboard operations, undo, redo, Chinese input methods and the controller keyboard. Enter confirms a single line; Enter inserts a newline in multiline mode, where Tab confirms. Tab also confirms a single line. Escape cancels after input method handling. The visible Confirm and Cancel guides provide mouse and controller actions.

The result callback receives dialog, result, text and user_data on the render thread. CRIMSON_DIALOG_YES supplies accepted UTF-8 text. CRIMSON_DIALOG_NO represents player cancellation and supplies a null text pointer. close_dialog cancels an active or queued request with CRIMSON_DIALOG_CANCELLED and a null pointer. Unregister removes pending callbacks. Copy accepted text before returning: retaining the callback pointer and reading it later accesses expired data.

The dialog collects text. The mod decides how to validate, apply and save it. Keep file writes on a worker, send owned copies to that worker and report persistence failures. A callback can submit another dialog; keep callbacks short and avoid waiting for a new result inside one. When submitting from a worker, synchronize shared state because the result may arrive before the submitting thread resumes. Stop producers before unregistering outside callbacks. Unregister waits for an active dialog result callback, so the callback must never wait for a worker that is unregistering. Release dialog state after unregister returns. Never unload the mod from its callback.

### C++ example

This example loads the initial value before initialization. Call Open and read Failed on the render thread, such as from a mod button callback. The supplied save function must enqueue an owned string for atomic file replacement on a worker and report later disk failures through the mod's normal status UI. For example, accepting `Camp\nSupplies` in multiline mode queues exactly that two-line text.

```cpp
#include "crimson_mod_menu.hpp"
#include <string>
#include <utility>

class NotePrompt {
    crimson::Client client_;
    crimson::Mod mod_{client_, "note_prompt"};
    std::string text_;
    void (*enqueueSave_)(std::string) = nullptr;
    CrimsonDialogHandle pending_ = 0;
    bool registered_ = false;
    bool failed_ = false;

    static void Result(CrimsonDialogHandle, CrimsonDialogResult result,
                       const char* text, void* user) noexcept {
        auto& self = *static_cast<NotePrompt*>(user);
        self.pending_ = 0;
        if (result != CRIMSON_DIALOG_YES || !text) return;
        try {
            self.text_ = text;
            self.enqueueSave_(self.text_);
        } catch (...) {
            self.failed_ = true;
        }
    }

public:
    bool Initialize(std::string loadedText, void (*enqueueSave)(std::string)) {
        if (!enqueueSave || !client_.Connect()) return false;
        const auto& api = client_.Api();
        if (!CRIMSON_API_HAS(api, show_input_dialog) ||
            !CRIMSON_API_HAS(api, show_multiline_input_dialog)) return false;
        text_ = std::move(loadedText);
        enqueueSave_ = enqueueSave;
        registered_ = mod_.Register();
        return registered_;
    }

    bool Open(bool multiline) {
        if (!registered_ || pending_) return false;
        CrimsonInputDialogOptions options{};
        options.struct_size = sizeof(options);
        options.title = "Edit note";
        options.initial_text = text_.c_str();
        options.max_bytes = multiline ? 4096 : 128;
        options.on_result = &Result;
        options.user_data = this;
        pending_ = multiline ? mod_.ShowMultilineInputDialog(options)
                             : mod_.ShowInputDialog(options);
        failed_ = pending_ == 0;
        return pending_ != 0;
    }

    bool Failed() const { return failed_; }

    bool Shutdown() {
        if (registered_ && !mod_.Unregister()) return false;
        registered_ = false;
        pending_ = 0;
        return true;
    }
};
```

Call Initialize outside DllMain after loading configuration and starting the save worker. Handle false by keeping the feature unavailable and allowing a later initialization attempt. During shutdown, stop new Open requests, call Shutdown outside callbacks, drain and stop the save worker, and finally destroy the NotePrompt object. Keep the host module loaded until cleanup finishes. See [Safety](Safety.md) and [Configuration](Configuration.md).
