#pragma once

#include "cmm_tsf_ime.h"
#include <msctf.h>

namespace cmm::ime {
// 普通输入法只读取原生当前页；虚拟键盘读取整组候选，避免逐帧补取和视觉跳变。
// Ordinary IME input reads only the native current page; the virtual keyboard reads a whole batch to avoid frame-by-frame refills and visual jumps.
bool ExtractCandidateSnapshot(ITfCandidateListUIElement* element, ImeCandidateSnapshot& snapshot);
// 按可用宽度补齐一个完整批次，调用方在布局前预留词间空隙。
// Fill one complete batch for the available width; callers reserve item gaps before layout.
bool FillKeyboardCandidates(ITfCandidateListUIElement* element, const ui::UiTheme& theme,
                            ImeCandidateSnapshot& snapshot, float availableWidth);
// 返回候选条至少可显示一项时的最小左右留白。
// Return the minimum side inset needed for at least one matchable item in the virtual-keyboard strip.
float KeyboardCandidateInset() noexcept;
// 返回虚拟键盘相邻候选词的固定间隙。
// Return the fixed gap between virtual-keyboard candidates.
float KeyboardCandidateGap() noexcept;
// 按同一批词的实际宽度与指定间距判断宽度请求是否已经满足。
// Check whether a width request is satisfied using the same measured batch and requested item gaps.
bool KeyboardCandidatesFit(const ui::UiTheme& theme, const ImeCandidateSnapshot& snapshot,
                           float availableWidth, float gap);
}
