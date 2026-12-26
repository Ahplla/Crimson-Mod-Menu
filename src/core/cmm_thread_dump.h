#pragma once

#include <windows.h>

#include <string_view>

namespace cmm::thread_dump {

using WindowProvider = HWND (*)();
inline constexpr int kMaxReportsPerType = 5;

// 判断模块名是否属于线程启动链路的系统模块，例如 ntdll、kernel32 与 CRT 运行时。
// Reports whether a module name belongs to the system thread start chain, such as ntdll, kernel32 and the CRT runtime.
bool IsThreadStartModule(std::wstring_view name);

void SetRetentionLimit(int limit);
bool Start(const wchar_t* logBase, WindowProvider window = nullptr);
bool Stop();
void OnException(EXCEPTION_POINTERS* exception, bool unhandled);
void OnCallbackTimeout(DWORD threadId);
// 在独立子进程（rundll32 或测试宿主进程）中执行跨进程转储请求，返回 Win32 错误码
// Execute an out-of-process dump request inside a child process (rundll32 or test host) and return a Win32 error code
DWORD RunOutOfProcessDumpJob(const wchar_t* commandLine);

}
