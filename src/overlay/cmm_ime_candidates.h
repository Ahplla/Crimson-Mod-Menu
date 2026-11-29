#pragma once

#include "cmm_tsf_ime.h"
#include <msctf.h>

namespace cmm::ime {
// 普通输入法始终只读取原生当前页；虚拟键盘在一行尚有空间时单独追加一个候选。
// Ordinary IME input reads only the native current page; the virtual keyboard separately appends one candidate while its row has space.
bool ExtractCandidateSnapshot(ITfCandidateListUIElement* element, ImeCandidateSnapshot& snapshot);
bool AppendKeyboardCandidate(ITfCandidateListUIElement* element, ImeCandidateSnapshot& snapshot);
}
