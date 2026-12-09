#pragma once

#include <windows.h>

namespace cmm::thread_dump {

using WindowProvider = HWND (*)();
inline constexpr int kMaxReportsPerType = 5;
void SetRetentionLimit(int limit);
bool Start(const wchar_t* logBase, WindowProvider window = nullptr);
bool Stop();
void OnException(EXCEPTION_POINTERS* exception, bool unhandled);
void OnCallbackTimeout(DWORD threadId);

}
