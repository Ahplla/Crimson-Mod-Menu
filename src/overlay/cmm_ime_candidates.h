#pragma once

#include "cmm_tsf_ime.h"
#include <msctf.h>

namespace cmm::ime {
// 仅读取原生当前页候选，虚拟键盘直接复用第一页与正常翻页。
// Read only the native current candidate page; the virtual keyboard reuses the first page and normal paging directly.
bool ExtractCandidateSnapshot(ITfCandidateListUIElement* element, ImeCandidateSnapshot& snapshot);
// 返回候选条至少可显示一项时的最小左右留白。
// Return the minimum side inset needed for at least one matchable item in the virtual-keyboard strip.
float KeyboardCandidateInset() noexcept;
// 返回虚拟键盘相邻候选词的固定间隙。
// Return the fixed gap between virtual-keyboard candidates.
float KeyboardCandidateGap() noexcept;
}
