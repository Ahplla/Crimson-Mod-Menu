#pragma once

// 异常观察器只复制固定数量的上下文，由诊断线程负责文件写入。
// The exception observer copies bounded context data. The diagnostics worker handles file I/O.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include "cmm_thread_dump.h"

namespace cmm::crash_capture {

inline HANDLE output = INVALID_HANDLE_VALUE;
inline PVOID handler = nullptr;
struct Observation {
    volatile LONG state = 0;
    DWORD thread = 0;
    ULONGLONG tick = 0;
    DWORD code = 0;
    ULONG64 address = 0, rip = 0, rsp = 0, operation = 0, target = 0;
};
inline Observation observations[8]{};

// 向预打开的崩溃句柄写入一行格式化文本，不使用堆分配。
// Write one formatted line to the pre-opened crash handle without heap allocation.
inline void line(const char* format, ...) {
    if (output == INVALID_HANDLE_VALUE) return;
    char text[2048];
    va_list args;
    va_start(args, format);
    int count = _vsnprintf_s(text, sizeof(text), _TRUNCATE, format, args);
    va_end(args);
    if (count < 0) count = static_cast<int>(std::strlen(text));
    DWORD written = 0;
    WriteFile(output, text, static_cast<DWORD>(count), &written, nullptr);
}

// 解析地址所属模块与模块内偏移并写入日志。
// Resolve the owning module and in-module offset for an address and log it.
inline void location(const char* label, ULONG64 address) {
    HMODULE owner_module = nullptr;
    char name[1024]{};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(address), &owner_module)) {
        // 预留一个字节给终止符并检查截断，避免路径被截断且无终止符时后续 %s 越界读取。
        // Reserve one byte for the terminator and check for truncation so a truncated, unterminated path cannot make the later %s read out of bounds.
        const DWORD nameLength = GetModuleFileNameA(owner_module, name, static_cast<DWORD>(sizeof(name)) - 1);
        if (nameLength == 0 || nameLength >= sizeof(name) - 1) {
            name[0] = '\0';
        } else {
            name[nameLength] = '\0';
        }
    }
    line("%s address=0x%llx module=%s offset=0x%llx\r\n", label, address, name,
         owner_module ? address - reinterpret_cast<ULONG64>(owner_module) : 0);
}

// 每个槽位仅写入一次。异常线程从不等待转储或访问模块列表。
// Each slot is single-use. The faulting thread never waits for a dump or looks up modules.
inline LONG CALLBACK observe(EXCEPTION_POINTERS* pointers) {
    if (!pointers || !pointers->ExceptionRecord || !pointers->ContextRecord) return EXCEPTION_CONTINUE_SEARCH;
    const auto code = pointers->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_STACK_OVERFLOW &&
        code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_IN_PAGE_ERROR && code != 0xc0000409) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    for (auto& slot : observations) {
        if (InterlockedCompareExchange(&slot.state, 1, 0) != 0) continue;
        const auto& record = *pointers->ExceptionRecord;
        slot.thread = GetCurrentThreadId();
        slot.tick = GetTickCount64();
        slot.code = code;
        slot.address = reinterpret_cast<ULONG64>(record.ExceptionAddress);
        slot.rip = pointers->ContextRecord->Rip;
        slot.rsp = pointers->ContextRecord->Rsp;
        slot.operation = record.NumberParameters >= 1 ? record.ExceptionInformation[0] : 0;
        slot.target = record.NumberParameters >= 2 ? record.ExceptionInformation[1] : 0;
        InterlockedExchange(&slot.state, 2);
        if (&slot == observations) thread_dump::OnException(pointers, false);
        break;
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

inline void drain() {
    for (auto& slot : observations) {
        if (InterlockedCompareExchange(&slot.state, 3, 2) != 2) continue;
        line("first-chance tick=%llu tid=%lu code=0x%08lx rip=%llx rsp=%llx info0=%llx info1=%llx\r\n",
             slot.tick, slot.thread, slot.code, slot.rip, slot.rsp, slot.operation, slot.target);
        location("exception", slot.address);
    }
}

// 预打开日志文件、保留 64 KiB 栈溢出保护区并注册高优先级 VEH（幂等）。
// Pre-open the crash log file, reserve 64 KiB stack guarantee, and register the first-position VEH (idempotent).
inline void install(const wchar_t* base_path = nullptr) {
    if (handler) return;
    wchar_t path[2048]{};
    if (base_path && base_path[0]) {
        swprintf_s(path, L"%s-crash-%lu.log", base_path, GetCurrentProcessId());
    } else {
        const auto n = GetModuleFileNameW(nullptr, path, 2048);
        if (!n || n >= 2048) return;
        auto* slash = wcsrchr(path, L'\\');
        if (!slash) return;
        const auto used = static_cast<size_t>(slash + 1 - path);
        swprintf_s(path + used, 2048 - used, L"CrimsonModMenu-crash-%lu.log", GetCurrentProcessId());
    }
    output = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
                         nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (output == INVALID_HANDLE_VALUE) return;
    ULONG reserve = 64 * 1024;
    SetThreadStackGuarantee(&reserve);
    for (auto& slot : observations) InterlockedExchange(&slot.state, 0);
    handler = AddVectoredExceptionHandler(1, observe);
    line("capture installed build=%s %s pid=%lu; exceptions are observed, never handled\r\n",
         __DATE__, __TIME__, GetCurrentProcessId());
}

// 卸载 VEH 并关闭预打开的崩溃日志文件句柄（幂等）。
// Remove the VEH and close the pre-opened crash log handle (idempotent).
inline void uninstall() {
    if (handler) {
        RemoveVectoredExceptionHandler(handler);
        handler = nullptr;
    }
}

inline void close_output() {
    drain();
    if (output != INVALID_HANDLE_VALUE) {
        CloseHandle(output);
        output = INVALID_HANDLE_VALUE;
    }
}

} // namespace cmm::crash_capture
