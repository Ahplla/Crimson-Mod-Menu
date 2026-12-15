#pragma once

#include "overlay/cmm_overlay_input.h"

namespace cmm::test {

// 仅替换绑定检查读取的按键状态，提前返回时也会恢复之前的读取方式。
// Provide known modifier keys without changing Windows keyboard state.
// 即使断言提前退出，也恢复之前的状态读取器。
// Restore the previous reader even if an assertion returns early.
class ScopedKeyboardState {
public:
    ScopedKeyboardState() = default;
    ScopedKeyboardState(const ScopedKeyboardState&) = delete;
    ScopedKeyboardState& operator=(const ScopedKeyboardState&) = delete;

    ~ScopedKeyboardState() { OverlayInput::SetBindingKeyStateForTests(previous_); }

    void SetModifiers(UINT modifiers) {
        keys_[VK_CONTROL] = (modifiers & MOD_CONTROL) != 0;
        keys_[VK_SHIFT] = (modifiers & MOD_SHIFT) != 0;
        keys_[VK_MENU] = (modifiers & MOD_ALT) != 0;
    }

private:
    OverlayInput::BindingKeyState keys_{};
    const OverlayInput::BindingKeyState* previous_ = OverlayInput::SetBindingKeyStateForTests(&keys_);
};

} // namespace cmm::test
