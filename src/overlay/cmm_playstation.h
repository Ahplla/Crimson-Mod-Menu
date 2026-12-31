#pragma once

#include <windows.h>
#include <Xinput.h>
#include <cstdint>
#include <span>

namespace cmm {

// 两代手柄都使用 0x01 报告，必须先按设备型号区分按键和扳机的位置。
// Both generations use report 0x01. Select the button and trigger layout by device first.
inline bool DecodePlayStationReport(DWORD vendor, DWORD product, std::span<const std::uint8_t> report,
                                    XINPUT_GAMEPAD& pad) noexcept {
    if (vendor != 0x054c || report.empty()) return false;
    const bool dualShock4 = product == 0x05c4 || product == 0x09cc || product == 0x0ba0;
    const bool dualSense = product == 0x0ce6 || product == 0x0df2;
    if (!dualShock4 && !dualSense) return false;

    const auto id = report.front();
    const auto size = report.size();
    const bool simple = id == 1 && (size == 10 || size == 78);
    const bool usb = id == 1 && size == 64;
    std::size_t offset = 1;
    if (dualShock4) {
        // 蓝牙增强报告有两个额外头字节。第二代也会通过蓝牙发送补齐到 128 字节的基础报告。
        // Enhanced Bluetooth reports have two extra header bytes. Revision 2 can also pad basic reports to 128 bytes.
        if (id >= 0x11 && id <= 0x19 && size >= 78 && (report[1] & 0x80)) offset = 3;
        else if (!simple && !usb && !(id == 1 && size == 128)) return false;
        // 无线适配器在手柄断开后仍会发送报告。
        // The wireless adapter keeps sending reports after the controller disconnects.
        if (product == 0x0ba0 && (!usb || (report[31] & 0x04))) return false;
    } else if (id == 0x31 && size == 78) {
        offset = 2;
    } else if (!simple && !usb) {
        return false;
    }
    const bool buttonsFirst = dualShock4 || simple;
    const auto* data = report.data() + offset;
    const auto* buttons = data + (buttonsFirst ? 4 : 7);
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
    pad.bLeftTrigger = data[buttonsFirst ? 7 : 4];
    pad.bRightTrigger = data[buttonsFirst ? 8 : 5];
    return true;
}

}
