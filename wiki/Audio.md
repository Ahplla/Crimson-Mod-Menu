# Menu Audio

Crimson Mod Menu includes native game UI sounds for list navigation, changing settings, tab selection, buttons, confirmations, cancellation, and opening or closing the complete menu. Menu Sound Volume controls both menu sounds and sounds requested by participating mods on a 0 through 100 scale.

## Audio readiness

Audio belongs to CrimsonModMenuApiV1. Connect once, then check Client::HasAudio for playback support and Client::IsAudioAvailable for output device readiness. Device readiness can change at any time, so handle a false return without blocking the player action.

| Operation | Parameters | Result |
| --- | --- | --- |
| audio_is_available | None | 1 while audio output is ready, otherwise 0 |
| play_ui_sound | uint32_t sound, float volume | 1 if accepted, otherwise 0 |
| play_ui_event | const char* event_name, float volume | 1 if accepted, otherwise 0 |
| ui_sound_event_name | uint32_t sound | Host owned read only event name, or null for an invalid sound |

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Query audio capability and device readiness through App::Client().
bool CanPlayMenuAudio(crimson::App& app) {
    return app.Client().HasAudio() && app.Client().IsAudioAvailable();
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool CanPlayMenuAudioLegacy(crimson::Client& client) {
    return client.HasAudio() && client.IsAudioAvailable();
}
```

#### C API

```c
int CanPlayMenuAudioC(const CrimsonModMenuApiV1* api) {
    if (!api || !CRIMSON_API_HAS(*api, audio_is_available)) return 0;
    return api->audio_is_available() != 0;
}
```

<!-- sdk-tabs:end -->

## Catalogue & custom event playback

All enum names use the CRIMSON_SOUND_ prefix. Volume must be finite and within 0 through 1, scaling the native cue gain and Menu Sound Volume.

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

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Play a catalogue sound cue or named event once after an accepted custom UI action.
void PlayCustomFeedback(crimson::App& app, bool confirmed) {
    if (confirmed) {
        app.Client().PlayUiSound(CRIMSON_SOUND_CONFIRM, 0.75f);
    } else {
        app.Client().PlayUiSound("ui__button__click__x", 0.75f);
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void PlayCustomFeedbackLegacy(crimson::Client& client, bool confirmed) {
    if (confirmed) {
        client.PlayUiSound(CRIMSON_SOUND_CONFIRM, 0.75f);
    } else {
        client.PlayUiSound(CRIMSON_SOUND_CANCEL, 0.75f);
    }
}
```

#### C API

```c
void PlayCustomFeedbackC(const CrimsonModMenuApiV1* api, int confirmed) {
    if (!api) return;
    if (confirmed && CRIMSON_API_HAS(*api, play_ui_sound)) {
        api->play_ui_sound(CRIMSON_SOUND_CONFIRM, 0.75f);
    } else if (!confirmed && CRIMSON_API_HAS(*api, play_ui_event)) {
        api->play_ui_event("ui__button__click__x", 0.75f);
    }
}
```

<!-- sdk-tabs:end -->

## Ownership & troubleshooting

ui_sound_event_name returns host owned read only storage valid until host unload; never free or modify it. Request audio playback outside DllMain and stop callers before clearing the client or unloading the host. If playback is silent, check Menu Sound Volume, the Windows mixer, and audio_is_available. See [Configuration](Configuration.md) and [Safety](Safety.md).
