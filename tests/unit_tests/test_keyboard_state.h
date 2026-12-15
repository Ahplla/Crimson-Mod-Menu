#pragma once

#include <windows.h>

namespace cmm::test {

// 仅为当前测试线程设置修饰键，提前返回时也会恢复原来的键盘状态。
// The matchers read GetKeyState. Set modifiers on this test thread only and
// restore its keyboard state even if an assertion returns early.
class ScopedKeyboardState {
public:
    ScopedKeyboardState() = default;
    ScopedKeyboardState(const ScopedKeyboardState&) = delete;
    ScopedKeyboardState& operator=(const ScopedKeyboardState&) = delete;

    ~ScopedKeyboardState() {
        if (captured_) SetKeyboardState(original_);
    }

    bool SetModifiers(UINT modifiers) const {
        if (!captured_) return false;
        BYTE keys[256]{};
        if (modifiers & MOD_CONTROL) keys[VK_CONTROL] = keys[VK_LCONTROL] = 0x80;
        if (modifiers & MOD_SHIFT) keys[VK_SHIFT] = keys[VK_LSHIFT] = 0x80;
        if (modifiers & MOD_ALT) keys[VK_MENU] = keys[VK_LMENU] = 0x80;
        return SetKeyboardState(keys) != FALSE;
    }

private:
    BYTE original_[256]{};
    const bool captured_ = GetKeyboardState(original_) != FALSE;
};

} // namespace cmm::test
