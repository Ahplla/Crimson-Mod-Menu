# Toast Notifications

A Toast is a notification submitted explicitly by a mod. It can appear during gameplay with the menu closed and captures no keyboard, mouse or controller input. Use it for short results such as a saved preset or a completed action. Use [Dialogs](Dialogs.md) when a player must answer a question.

All Toast operations belong to CrimsonModMenuApiV1. Check each required member with CRIMSON_API_HAS after connecting through CrimsonModMenu_GetApi. The API and registration ABI versions remain 1.

## Styles and timing

| Style | Value | Content and placement |
| --- | --- | --- |
| CRIMSON_TOAST_SHORT | 0 | A centered single line near the top of the viewport, with a game patterned background |
| CRIMSON_TOAST_PANEL | 1 | A panel toward the upper left, with a game ink label, wrapping body text and an optional title |
| CRIMSON_TOAST_EVENT | 2 | An event notification toward the upper left, with an ink backdrop, an optional gold title, an optional subtitle and wrapping white body text |

These styles adapt game notification materials and motion for mod messages. EVENT follows the game's live expedition event notification, with a 24 pixel gold title and 19 pixel white body at the reference display scale. It uses the live notification presentation rather than the wide rows, selection outline and timestamps shown in notification history. Its backdrop reveals itself with the game ink spread parameters, retimed to the mod's entrance, hold and exit durations. The host scales it with the viewport; pixel level material effects are approximated.

Choose a compact message that remains useful when the game is moving behind it. Short messages remain on one line; long text can be clipped by the viewport. PANEL and EVENT support multiple lines and have a bounded visible area, so split a long explanation into an ordinary settings description or custom page.

CrimsonToastDefaults initializes a short Toast with 3,000 milliseconds of visible hold time and 500 milliseconds each for entrance and exit. Both transitions are enabled by default. Mods can set their own timings; zero skips the corresponding transition. The whole default lifetime is 4 seconds after the notification first starts rendering. Waiting in the queue does not consume that lifetime.

| CrimsonToast field | Contract |
| --- | --- |
| struct_size | sizeof(CrimsonToast), or CRIMSON_TOAST_BYTES_V1 for a descriptor that declares only the original fields |
| style | CRIMSON_TOAST_SHORT, CRIMSON_TOAST_PANEL or CRIMSON_TOAST_EVENT |
| title | Optional UTF 8 title, up to CRIMSON_TOAST_MAX_TITLE_BYTES (256) excluding the terminator; empty for SHORT; no tabs or line breaks |
| subtitle | Optional UTF 8 subtitle, up to CRIMSON_TOAST_MAX_SUBTITLE_BYTES (256) excluding the terminator; PANEL and EVENT only; no tabs or line breaks |
| message | Required nonempty UTF 8 text, up to CRIMSON_TOAST_MAX_TEXT_BYTES (1,024) excluding the terminator; SHORT rejects tabs and line breaks |
| duration_ms | Hold duration from 1 through 60,000 milliseconds |
| fade_in_ms | Entrance duration from 0 through 60,000 milliseconds |
| fade_out_ms | Exit duration from 0 through 60,000 milliseconds |
| reserved | Zero |

The subtitle is placed directly under the title, before the body text. The title and the subtitle are both optional: an empty title reserves no line and the remaining text moves up. Toasts carry no icon, so the event style uses the full notification width for its text and scales the rule under it by the same ratio. A descriptor that declares only CRIMSON_TOAST_BYTES_V1 is treated as carrying no subtitle.

Text must be null terminated, readable and unchanged throughout a call. The host copies the text and scalar options before returning. A temporary string or descriptor may be released after the call completes. Other control characters are rejected. Localize the text before submission; existing notifications keep the text submitted with them.

## Operations and queue

| Member | Parameters | Result |
| --- | --- | --- |
| show_toast | mod_id, const CrimsonToast* toast | Nonzero CrimsonToastHandle on acceptance, zero on rejection |
| update_toast | mod_id, handle, const CrimsonToast* toast | 1 replaces an owned notification, otherwise 0 |
| dismiss_toast | mod_id, handle | 1 requests removal of an owned notification, otherwise 0 |
| cancel_toast | mod_id, handle | 1 removes an owned notification immediately, otherwise 0 |

Register the mod before submitting notifications. Up to CRIMSON_TOAST_MAX_PER_MOD (eight) notifications per mod and CRIMSON_TOAST_MAX_TOTAL (32) overall may be retained, including the currently visible notification. The host displays one at a time in submission order. A full queue, invalid options or an unregistered owner rejects a new submission; report the result through ordinary mod status or skip redundant feedback rather than retrying repeatedly during one frame.

update_toast replaces the message and options of a queued or active Toast and restarts its timing on the next rendered frame. A rejected update keeps the previous request. An update after dismissal has been requested is rejected. dismiss_toast immediately removes a queued Toast; for the active Toast it begins the configured exit from its current visual state on the next rendered frame. cancel_toast removes either kind immediately. Handles belong to their submitting mod; another mod cannot update, dismiss or cancel them. An expired or already removed handle returns 0.

In General, Mod Notifications, the Show Mod Notifications toggle controls the host setting Notifications, Enabled, which defaults to true. Turning it off clears active and queued Toasts and rejects new submissions and updates. Re-enabling it permits future submissions; cleared notifications do not return. See [Configuration](Configuration.md).

Unregistering or replacing a mod's registration clears its notifications. Notifications do not invoke callbacks, play a sound automatically or save configuration. They are transient; do not persist their handles across sessions or registration changes.

## C++ example

The following example assumes the public SDK declarations are available. Run its methods on one lifecycle thread outside DllMain. The application supplies configuration loading and saving, and marshals any worker completion or host callback onto that thread before calling Completed.

```cpp
struct NotificationPreferences {
    bool enabled = true;
    uint32_t holdMs = 3000;
    uint32_t entranceMs = 500;
    uint32_t exitMs = 500;
};

class CompletionNotices {
public:
    CompletionNotices() : mod_(client_, "completion_notices") {}

    bool Start(HMODULE host, const NotificationPreferences& saved) {
        if (registered_ || !Valid(saved) || !client_.Connect(host)) return false;
        if (!CRIMSON_API_HAS(client_.Api(), show_toast)) return false;
        preferences_ = saved;
        CrimsonModRegistration registration{};
        registration.fallback_name = "Completion Notices";
        registered_ = mod_.Register(registration);
        return registered_;
    }

    bool Completed(const std::string& localizedMessage) {
        if (!registered_) return false;
        if (!preferences_.enabled) return true;
        auto toast = CrimsonToastDefaults();
        toast.message = localizedMessage.c_str();
        toast.duration_ms = preferences_.holdMs;
        toast.fade_in_ms = preferences_.entranceMs;
        toast.fade_out_ms = preferences_.exitMs;
        return mod_.ShowToast(toast) != 0;
    }

    bool SetPreferences(const NotificationPreferences& next,
                        bool (*save)(const NotificationPreferences&)) {
        if (!Valid(next) || !save || !save(next)) return false;
        preferences_ = next;
        return true;
    }

    bool Stop() {
        if (registered_ && !mod_.Unregister()) return false;
        registered_ = false;
        return true;
    }

private:
    static bool Valid(const NotificationPreferences& value) {
        return value.holdMs >= 1 && value.holdMs <= 60000 &&
               value.entranceMs <= 60000 && value.exitMs <= 60000;
    }
    crimson::Client client_;
    crimson::Mod mod_;
    NotificationPreferences preferences_;
    bool registered_ = false;
};
```

Load saved preferences into an owned NotificationPreferences before Start, using validated defaults if no file exists. Implement save by writing the complete configuration to a temporary file, checking the write and replacing the previous file only after success. SetPreferences keeps the existing in-memory values when saving fails. Handle false results outside the render callback without interrupting a completed gameplay action.

For a titled message, set style to CRIMSON_TOAST_PANEL or CRIMSON_TOAST_EVENT and supply an optional title plus a concise body. Add a subtitle when the title needs a short second line. Changing only style preserves the default 500 millisecond entrance and exit; mods can override either duration. All styles use the same CrimsonToast descriptor and operations. An older host can support Toast operations while rejecting a newer style, so check the submission result and use SHORT or PANEL as a fallback when appropriate.

Retain a returned handle only when the mod needs to update or dismiss that notification; check the corresponding table members first. Completion callbacks own no notification storage after submission because the host copies it.

## Lifetime and thread responsibilities

Toast operations may run on ordinary threads, including host callbacks, while the host and mod registration remain valid. Never call them from DllMain. Coordinate shutdown with producers: stop or join workers first, unregister while mod callback state still exists, then release that state and the host reference. A submission racing with unregister can fail; a copied function pointer called after host unload can execute freed memory.

Passing a pointer to a destroyed or concurrently modified string is unsafe even though the host copies it. Build the message in owned storage, serialize changes to that storage during the call, and release it after the result returns. The example uses one lifecycle thread for precisely that ownership boundary.
