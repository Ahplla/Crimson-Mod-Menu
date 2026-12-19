#pragma once

#include <windows.h>
#include <Xinput.h>
#include <cstdint>
#include <span>

namespace cmm {

// 把 DualSense USB 与蓝牙输入报告转换成宿主使用的手柄状态。
// Decode DualSense USB and Bluetooth reports into the host's common gamepad state.
inline bool DecodeDualSense(std::span<const std::uint8_t> report, XINPUT_GAMEPAD& pad) noexcept {
    if (report.empty()) return false;
    const bool simple = report[0] == 1 && (report.size() == 10 || report.size() == 78);
    const bool usb = report[0] == 1 && report.size() == 64;
    const bool bluetooth = report[0] == 0x31 && report.size() == 78;
    if (!simple && !usb && !bluetooth) return false;
    const auto* data = report.data() + (bluetooth ? 2 : 1);
    const auto* buttons = data + (simple ? 4 : 7);
    constexpr WORD hat[] = {1, 9, 8, 10, 2, 6, 4, 5};
    constexpr WORD face[] = {XINPUT_GAMEPAD_X, XINPUT_GAMEPAD_A, XINPUT_GAMEPAD_B, XINPUT_GAMEPAD_Y};
    constexpr WORD extra[] = {XINPUT_GAMEPAD_LEFT_SHOULDER, XINPUT_GAMEPAD_RIGHT_SHOULDER,
        0, 0, XINPUT_GAMEPAD_BACK, XINPUT_GAMEPAD_START, XINPUT_GAMEPAD_LEFT_THUMB, XINPUT_GAMEPAD_RIGHT_THUMB};
    pad = {};
    const unsigned direction = buttons[0] & 15;
    if (direction < 8) pad.wButtons = hat[direction];
    for (unsigned i = 0; i < 4; ++i)
        if (buttons[0] & (0x10u << i)) pad.wButtons |= face[i];
    for (unsigned i = 0; i < 8; ++i)
        if (buttons[1] & (1u << i)) pad.wButtons |= extra[i];
    const auto axis = [](int value, bool invert) -> SHORT {
        const int centered = value - 128;
        const int scaled = centered < 0 ? centered * 256 : centered * 32767 / 127;
        return static_cast<SHORT>(invert ? (scaled == -32768 ? 32767 : -scaled) : scaled);
    };
    pad.sThumbLX = axis(data[0], false);
    pad.sThumbLY = axis(data[1], true);
    pad.sThumbRX = axis(data[2], false);
    pad.sThumbRY = axis(data[3], true);
    pad.bLeftTrigger = data[simple ? 7 : 4];
    pad.bRightTrigger = data[simple ? 8 : 5];
    return true;
}

}
