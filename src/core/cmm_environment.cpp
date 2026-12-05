#include "core/cmm_environment.h"

#include <windows.h>
#include <dxgi1_4.h>

#include <array>
#include <cstdio>
#include <mutex>

// 本文件：诊断页运行环境快照实现 —— 系统版本、CPU、内存、显卡、显示模式与游戏可执行文件信息
// This file: implements the diagnostics environment snapshot — system version, CPU, memory, graphics adapter, display mode and game executable information

namespace cmm {
namespace {

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (size <= 0) return {};
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// 处理器名称来自注册表，与任务管理器显示一致
// The processor name comes from the registry and matches Task Manager
std::string ReadCpuName() {
    std::array<wchar_t, 512> value{};
    DWORD bytes = static_cast<DWORD>(value.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                     L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, value.data(), &bytes) != ERROR_SUCCESS) return {};
    std::wstring text(value.data());
    while (!text.empty() && (text.back() == L' ' || text.back() == L'\0')) text.pop_back();
    return WideToUtf8(text);
}

// 真实 Windows 版本号来自 RtlGetVersion，不受应用程序清单影响
// The real Windows version comes from RtlGetVersion and ignores the application manifest
std::string ReadWindowsVersion() {
    using RtlGetVersionFn = LONG(WINAPI*)(PRTL_OSVERSIONINFOW);
    RTL_OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto rtl = ntdll ? reinterpret_cast<RtlGetVersionFn>(GetProcAddress(ntdll, "RtlGetVersion")) : nullptr;
    if (!rtl || rtl(&info) != 0) return {};
    char text[64]{};
    std::snprintf(text, sizeof(text), "%lu.%lu build %lu", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
    return text;
}

// 首选显卡：跳过软件适配器，取显存最大的一个
// Preferred adapter: skip software devices and keep the one with the most VRAM
void ReadAdapter(std::string* model, std::uint64_t* vram_mib) {
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) || !factory) return;
    std::uint64_t best = 0;
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1* adapter = nullptr;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND) break;
        if (!adapter) continue;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            const std::uint64_t memory = desc.DedicatedVideoMemory / 1048576ull;
            if (memory >= best) {
                best = memory;
                if (model) *model = WideToUtf8(desc.Description);
                if (vram_mib) *vram_mib = memory;
            }
        }
        adapter->Release();
    }
    factory->Release();
}

// 主显示器当前模式
// Current mode of the primary monitor
void ReadPrimaryDisplay(std::uint32_t* width, std::uint32_t* height, std::uint32_t* refresh_hz) {
    struct Scan {
        bool found = false;
        DEVMODEW mode{};
    } scan;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM param) -> BOOL {
        auto* scan = reinterpret_cast<Scan*>(param);
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(monitor, &info) && (info.dwFlags & MONITORINFOF_PRIMARY) != 0) {
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
                scan->mode = mode;
                scan->found = true;
            }
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&scan));
    if (!scan.found) return;
    if (width) *width = scan.mode.dmPelsWidth;
    if (height) *height = scan.mode.dmPelsHeight;
    if (refresh_hz) *refresh_hz = scan.mode.dmDisplayFrequency;
}

// 游戏 EXE 的文件名与文件版本
// Game EXE file name and file version
void ReadGameExecutable(std::string* name, std::string* version) {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= path.size()) return;
    const std::wstring full(path.data(), length);
    if (name) {
        const std::size_t separator = full.find_last_of(L"\\/");
        *name = WideToUtf8(separator == std::wstring::npos ? full : full.substr(separator + 1));
    }
    if (!version) return;
    DWORD ignored = 0;
    const DWORD bytes = GetFileVersionInfoSizeW(full.c_str(), &ignored);
    if (bytes == 0) return;
    std::string data(bytes, '\0');
    if (!GetFileVersionInfoW(full.c_str(), 0, bytes, data.data())) return;
    VS_FIXEDFILEINFO* info = nullptr;
    UINT infoBytes = 0;
    if (!VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &infoBytes) || !info) return;
    char text[64]{};
    std::snprintf(text, sizeof(text), "%u.%u.%u.%u",
                  HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
                  HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    *version = text;
}

// 结束匿名命名空间。
// End the anonymous namespace.
}

const EnvironmentSnapshot& GetEnvironmentSnapshot() {
    static EnvironmentSnapshot snapshot;
    static std::once_flag once;
    // 只采集一次：DXGI 工厂与注册表读取都不适合每帧或每次重建页面时重复执行
    // Collect once: neither DXGI factory creation nor registry reads belong in a per-frame or per-rebuild path
    std::call_once(once, [] {
        snapshot.windows_version = ReadWindowsVersion();
        snapshot.cpu = ReadCpuName();
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        if (GlobalMemoryStatusEx(&memory)) {
            snapshot.ram_total_mib = memory.ullTotalPhys / 1048576ull;
            snapshot.ram_available_mib = memory.ullAvailPhys / 1048576ull;
        }
        ReadAdapter(&snapshot.gpu, &snapshot.vram_mib);
        ReadPrimaryDisplay(&snapshot.display_width, &snapshot.display_height, &snapshot.display_refresh_hz);
        ReadGameExecutable(&snapshot.game_exe, &snapshot.game_version);
    });
    return snapshot;
}

// 结束 cmm 命名空间。
// End the cmm namespace.
}
