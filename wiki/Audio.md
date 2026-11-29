# Menu Audio

Crimson Mod Menu includes native game UI sounds for list navigation, changing settings, tab selection, buttons, confirmations, cancellation, and opening or closing the complete menu. Sound follows the accepted interaction rather than animation frames. Hovering and scrolling the main settings list remain silent. Ordinary dialogs open and close silently; their confirmation, cancellation, and supported scroll actions provide feedback. Completed hold confirmations use the tick sound.

Menu Sound Volume controls menu sounds and sounds requested by participating mods. It accepts 0 through 100, defaults to 100, and is saved as Volume in the Audio configuration section. Zero mutes these sounds. This volume is independent of the game's volume settings. Native cue gain, pitch, and layered subtab playback are preserved; the game's live master effects and mixer settings can make its final output sound different.

## Audio operations

Audio belongs to CrimsonModMenuApiV1. Connect through CrimsonModMenu_GetApi once, then check CRIMSON_API_HAS for the audio members you need. Client::HasAudio checks playback support and Client::IsAudioAvailable checks output readiness. The API and registration ABI versions remain 1.

| Operation | Parameters | Result |
| --- | --- | --- |
| audio_is_available | None | 1 while audio output is ready, otherwise 0 |
| play_ui_sound | uint32_t sound, float volume | 1 if accepted, otherwise 0 |
| play_ui_event | const char* event_name, float volume | 1 if accepted, otherwise 0 |
| ui_sound_event_name | uint32_t sound | Host owned read only event name, or null for an invalid sound |

Sound must be a catalogue value below CRIMSON_SOUND_COUNT. Volume must be finite and within 0 through 1. It multiplies the native cue gain and Menu Sound Volume. Names are case sensitive and select the catalogue events below. The name none is an additional alias for silence. Unknown names, null names, invalid sound IDs, and invalid volumes return 0.

Acceptance means the request was accepted, not that sound has already reached a speaker. Device readiness can change after a query. A busy or unavailable output returns 0; handle that result without blocking the player's action or repeatedly retrying in the same frame. Silent cues and requests with volume zero return 1 without requiring an audio device. After a device becomes available again, future requests can resume.

## Catalogue

All enum names use the CRIMSON_SOUND_ prefix.

| Enum suffix | Native event | Intended feedback |
| --- | --- | --- |
| DEFAULT | ui__button__default | Setting adjustment and ordinary button |
| NAVIGATE | ui__quantity__control | Settings list direction input |
| SUB_TAB | ui_menu_tab_sub | Subtab selection, with both native layers |
| CONFIRM | ui__button__click__a | Confirmation |
| CANCEL | ui__button__click__x | Cancellation and back |
| CANCEL_ALTERNATE | ui__button__click__b | Alternate cancellation |
| TICK | ui__button__click__tick | Completed hold confirmation, alternating native variants |
| SCROLL | ui_button_click_control | Supported modal scroll and wheel selection |
| MENU_OPEN | ui__menu__open | Complete menu opening |
| MENU_CLOSE | ui__menu__close | Complete menu closing |
| TAB | ui__menu__tep | Top level tab selection |
| MODAL_OPEN | ui__modal_message__open | Explicit custom feedback |
| MODAL_CLOSE | ui__modal_message__close | Explicit custom feedback |
| SILENT | ui__button__qte__mute | Intentional silence |

MODAL_OPEN and MODAL_CLOSE are available for explicit mod requests. Ordinary host dialogs use their native silent opening and closing behavior.

## C++ usage

Client::Connect obtains every capability through the main table. HasAudio checks playback support; IsAudioAvailable checks current output readiness. Api exposes the table. PlayUiSound accepts either a CrimsonUiSound or an event name, with an optional volume defaulting to 1.0f. PlaySound remains available for existing integrations. Custom pages and custom rows own their feedback; standard host controls already provide their own sounds.

This example assumes the SDK declarations are in scope. The mod supplies its initialization, configuration, and callback lifecycle. All methods run on one mod owned thread; marshal callbacks to that thread if they arrive elsewhere.

```cpp
class ActionFeedback {
public:
    bool Initialize(HMODULE host, bool savedEnabled) {
        enabled_ = savedEnabled;
        return client_.Connect(host) && client_.HasAudio();
    }

    void SetEnabled(bool enabled) { enabled_ = enabled; }
    bool Enabled() const { return enabled_; }

    bool CustomActionCompleted() const {
        if (!enabled_) return true;
        return client_.PlayUiSound(CRIMSON_SOUND_CONFIRM, 0.7f);
    }

    void Shutdown() { client_ = {}; }

private:
    crimson::Client client_;
    bool enabled_ = true;
};
```

During initialization outside DllMain, load and validate the mod's saved preference, using true if absent, and pass it to Initialize. If negotiation fails, keep the mod usable with audio disabled or retry negotiation during a later normal lifecycle step. Invoke CustomActionCompleted once after a custom action succeeds. Treat false as unavailable feedback; the completed gameplay action remains successful.

When the preference changes, call SetEnabled and persist Enabled through the mod's save handler. Write a complete temporary file beside the destination, verify the write, and replace the destination atomically. Preserve the last valid file if saving fails and report the failure through the mod's normal status mechanism.

The mod owns this object and any callback user data. Keep them alive throughout every callback, and copy borrowed callback values before retaining them. Audio calls retain neither the event name nor other mod data after returning. ui_sound_event_name returns host owned storage: copy it if long term ownership is needed, and never free or modify the returned pointer.

Before Shutdown, disable or unregister callbacks and wait for running callbacks and worker calls to finish. Then clear the client and release mod state. Concurrently clearing a table while another thread calls it is a data race; using a copied function pointer after host unload can crash. Keep the host loaded throughout every call, serialize lifecycle changes with callers, and acquire a fresh table after host reload. Never call audio initialization or playback from DllMain. Request feedback from input or action callbacks, once per event, rather than every rendering frame.

## Troubleshooting

If feedback is silent, check Menu Sound Volume, the Windows output device and application mixer, main table capability checks and audio_is_available. A connected host can temporarily have no usable output device. The host automatically retries device initialization. audio_is_available reports device readiness even when Menu Sound Volume is zero.

See [Configuration](Configuration.md), [C++ helpers](Cpp.md), and [Safety](Safety.md) for related settings and lifecycle guidance.
