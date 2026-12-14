#pragma once

#include <windows.h>
#include <dxgi1_2.h>

#include <array>
#include <cwchar>
#include <iterator>

namespace cmm::dxgi {

// 只获取已经加载的模块。调用方在停止使用导出函数后释放引用。
// Resolve only loaded modules. The caller owns a reference while using their exports.
inline HMODULE RetainFactoryModule(const wchar_t* path) {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(0, path, &module)) return nullptr;
    if (GetProcAddress(module, "CreateDXGIFactory1") ||
        GetProcAddress(module, "CreateDXGIFactory2") ||
        GetProcAddress(module, "CreateDXGIFactory")) return module;
    FreeLibrary(module);
    return nullptr;
}

inline HMODULE RetainDxgi(bool application) {
    std::array<wchar_t, 32768> path;
    const DWORD capacity = static_cast<DWORD>(path.size());
    DWORD length = application ? GetModuleFileNameW(nullptr, path.data(), capacity)
                               : GetSystemDirectoryW(path.data(), capacity);
    if (!length || length >= capacity) return nullptr;
    if (application) {
        const auto* slash = std::wcsrchr(path.data(), L'\\');
        if (!slash) return nullptr;
        length = static_cast<DWORD>(slash - path.data());
    }
    constexpr wchar_t suffix[] = L"\\dxgi.dll";
    if (capacity - length < std::size(suffix)) return nullptr;
    std::wmemcpy(path.data() + length, suffix, std::size(suffix));
    return RetainFactoryModule(path.data());
}

// 诊断信息不应提前初始化游戏目录中的图形代理。
// Optional adapter diagnostics must not initialize a game-local graphics proxy.
inline HRESULT CreateDiagnosticFactory(IDXGIFactory1** result) {
    *result = nullptr;
    const auto module = RetainDxgi(false);
    if (!module) return E_NOINTERFACE;
    const auto create = reinterpret_cast<decltype(&CreateDXGIFactory1)>(
        GetProcAddress(module, "CreateDXGIFactory1"));
    const auto hr = create ? create(IID_PPV_ARGS(result)) : E_NOINTERFACE;
    FreeLibrary(module);
    return hr;
}

} // namespace cmm::dxgi
