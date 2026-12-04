// 验证内嵌 Ogg Vorbis 解码、公开 C ABI 边界和真实输入路由的发声与静音条件。
// Verify embedded Ogg Vorbis decoding, public C ABI boundaries and real input routing for sound and silence.
#include "audio/cmm_ui_audio.h"
#include "core/cmm_config.h"
#include "crimson_mod_menu.hpp"
#include "overlay/ui/cmm_ui_controller.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <limits>
#include <atomic>
#include <thread>
#include <vector>

namespace cmm::ui {
struct AudioInputTestAccess {
    static bool Input(UiController& c, std::vector<OverlayAction> actions = {}, MouseState mouse = {}) {
        return c.ProcessInputs(ComputeViewportMetrics(1920,1080), actions, mouse, "en-US");
    }
    static void Activate(UiController& c, DisplayRow& row) { c.ActivateRow(row); }
    static void Confirm(UiController& c, int choice) { c.ExecuteConfirmModalChoice(choice); }
};
}

namespace {
std::vector<unsigned> events;
void Capture(unsigned event, float) { events.push_back(event); }
}

int TestUiAudio() {
#define AUDIO_CHECK(x) do { if (!(x)) { std::printf("[FAIL] audio line %d: %s\n", __LINE__, #x); return 1; } } while (false)
    using namespace cmm;
    using namespace cmm::ui;
    CrimsonModMenuApiV1 api{};
    AUDIO_CHECK(crimson::LoadApi(api));
    AUDIO_CHECK(!crimson::LoadApi(api,nullptr) && !api.play_ui_sound);
    AUDIO_CHECK(crimson::LoadApi(api) && CRIMSON_API_HAS(api,ui_sound_event_name));
    AUDIO_CHECK(!api.play_ui_sound(CRIMSON_SOUND_COUNT, 1));
    AUDIO_CHECK(!api.play_ui_sound(0, -1) && !api.play_ui_sound(0, 1.01f));
    AUDIO_CHECK(!api.play_ui_sound(0, std::numeric_limits<float>::quiet_NaN()));
    AUDIO_CHECK(!api.play_ui_sound(0, std::numeric_limits<float>::infinity()));
    AUDIO_CHECK(!api.play_ui_event(nullptr,1) && !api.play_ui_event("not_an_embedded_event",1));
    AUDIO_CHECK(!api.ui_sound_event_name(CRIMSON_SOUND_COUNT));
    AUDIO_CHECK(api.play_ui_event("none",1) && api.play_ui_sound(CRIMSON_SOUND_SILENT,1));
    AUDIO_CHECK(!audio::Available() && !api.play_ui_sound(CRIMSON_SOUND_DEFAULT,1));

    // 原始导出帧数来自 CDKit，校验内嵌 Ogg Vorbis 解码后的采样率、声道与帧数。
    // Expected export frame counts come from CDKit; verify decoded Ogg Vorbis rate, channels and frame counts.
    constexpr unsigned frames[]{73218,85706,36913,85155,6650,11429,6650,76595,45470,20929,28296};
    for (unsigned i = 0; i < std::size(frames); ++i) {
        const auto resource = FindResourceW(nullptr, MAKEINTRESOURCEW(300+i), RT_RCDATA);
        AUDIO_CHECK(resource);
        const auto bytes = static_cast<const std::uint8_t*>(LockResource(LoadResource(nullptr,resource)));
        const auto size = SizeofResource(nullptr,resource);
        audio::DecodedPcm pcm;
        AUDIO_CHECK(audio::DecodeVorbisAudio({bytes,size},pcm));
        AUDIO_CHECK(pcm.rate == 48000 && pcm.channels == (i == 5 ? 1 : 2));
        AUDIO_CHECK(pcm.samples.size() / pcm.channels == frames[i]);
        audio::DecodedPcm truncated;
        AUDIO_CHECK(!audio::DecodeVorbisAudio({bytes,size/2},truncated) ||
            truncated.samples.size() / truncated.channels < frames[i]);
        AUDIO_CHECK(!audio::DecodeVorbisAudio({},truncated) && truncated.samples.empty());
        std::vector<std::uint8_t> damaged(bytes,bytes+size);
        damaged[0] ^= 0xff; damaged[1] ^= 0xff; damaged[2] ^= 0xff; damaged[3] ^= 0xff;
        AUDIO_CHECK(!audio::DecodeVorbisAudio(damaged,pcm) && pcm.samples.empty());
    }
    struct Restore { ~Restore() { audio::SetTestSink(nullptr); } } restore;
    audio::SetTestSink(Capture);
    events.clear();
    for (unsigned i = 0; i < CRIMSON_SOUND_COUNT; ++i) AUDIO_CHECK(api.play_ui_event(api.ui_sound_event_name(i),0.5f));
    AUDIO_CHECK(events.size() == CRIMSON_SOUND_COUNT-1);
    events.clear();
    UiController controller;
    auto& model = controller.TestModel();
    model.rows.resize(3);
    for (auto& row : model.rows) { row.kind = RowKind::Toggle; row.row_height = 80; }
    model.visibleListHeight = 200; model.totalContentHeight = 1000;
    AUDIO_CHECK(AudioInputTestAccess::Input(controller,{OverlayAction::NavDown}));
    AUDIO_CHECK(events == std::vector<unsigned>{CRIMSON_SOUND_NAVIGATE});
    events.clear();
    AUDIO_CHECK(AudioInputTestAccess::Input(controller));
    AUDIO_CHECK(events.empty());
    MouseState wheel{}; wheel.valid=true; wheel.wheelDelta=-1;
    AUDIO_CHECK(AudioInputTestAccess::Input(controller,{},wheel));
    AUDIO_CHECK(events.empty());
    model.inDetail = true; model.tabs.resize(2);
    AUDIO_CHECK(AudioInputTestAccess::Input(controller,{OverlayAction::NextTab}));
    AUDIO_CHECK(events == std::vector<unsigned>{CRIMSON_SOUND_SUB_TAB});
    events.clear();
    DisplayRow readonly; readonly.kind=RowKind::Button; readonly.item.read_only=true;
    AudioInputTestAccess::Activate(controller,readonly);
    AUDIO_CHECK(events.empty());
    model.confirmModal.active=true;
    AudioInputTestAccess::Confirm(controller,1);
    AUDIO_CHECK(events == std::vector<unsigned>{CRIMSON_SOUND_CANCEL});
    events.clear();
    model.confirmModal.active=true;
    model.confirmModal.keyguides.resize(2);
    model.confirmModal.keyguides[0].holdMs=500;
    AudioInputTestAccess::Confirm(controller,0);
    AUDIO_CHECK(events == std::vector<unsigned>{CRIMSON_SOUND_TICK});
    events.clear();
    controller.NotifyOpened();
    controller.NotifyClosing();
    controller.NotifyClosing();
    AUDIO_CHECK((events == std::vector<unsigned>{CRIMSON_SOUND_MENU_OPEN,CRIMSON_SOUND_MENU_CLOSE}));
    events.clear();
    AUDIO_CHECK(AudioInputTestAccess::Input(controller));
    AUDIO_CHECK(events.empty());
    const auto savedVolume = HostConfigStore::Instance().GetSnapshot().ui_sound_volume;
    HostConfigStore::Instance().UpdateUiSoundVolume(25);
    AUDIO_CHECK(HostConfigStore::Instance().GetSnapshot().ui_sound_volume == 25);
    HostConfigStore::Instance().UpdateUiSoundVolume(101);
    AUDIO_CHECK(HostConfigStore::Instance().GetSnapshot().ui_sound_volume == 25);
    HostConfigStore::Instance().UpdateUiSoundVolume(savedVolume);
    audio::Shutdown();
    std::printf("[PASS] TestUiAudio\n");
    return 0;
}

// 独立硬件冒烟验证：真实设备、全部事件、并发请求与关闭重启；主音量为零。
// Separate hardware smoke test: real device, every event, concurrent requests and restart, with master volume zero.
int TestUiAudioDevice() {
    using namespace cmm::audio;
    SetTestSink(nullptr);
    SetVolume(0);
    struct Restore { ~Restore() { Shutdown(); SetVolume(1); } } restore;
    for (unsigned pass = 0; pass < 2; ++pass) {
        AUDIO_CHECK(Initialize(GetModuleHandleW(nullptr)));
        const auto deadline = GetTickCount64() + 5000;
        while (!Available() && GetTickCount64() < deadline) Sleep(5);
        AUDIO_CHECK(Available());
        for (unsigned sound = 0; sound < CRIMSON_SOUND_SILENT; ++sound) {
            const auto submitted = SubmittedForTests();
            const auto limit = GetTickCount64() + 1000;
            AUDIO_CHECK(Play(sound));
            while (SubmittedForTests() == submitted && GetTickCount64() < limit) Sleep(2);
            AUDIO_CHECK(SubmittedForTests() > submitted && Available());
        }
        std::atomic<bool> finished{false};
        std::thread producer([&] {
            while (!finished.load()) { Play(CRIMSON_SOUND_DEFAULT,0.1f); SwitchToThread(); }
        });
        Shutdown();
        finished.store(true);
        producer.join();
        AUDIO_CHECK(!Available() && !Play(CRIMSON_SOUND_DEFAULT));
    }
    std::printf("[PASS] TestUiAudioDevice: all native cues submitted, concurrent shutdown and restart passed\n");
    return 0;
}
