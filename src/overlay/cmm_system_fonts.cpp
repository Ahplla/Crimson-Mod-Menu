#include "cmm_system_fonts.h"

#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>

namespace cmm {
namespace {
std::mutex g_catalogMutex;
BackgroundTask<SystemFontCatalog> g_catalog;

struct FontFile {
    std::filesystem::path path;
    unsigned faceIndex;
    bool regular;
};
using FontIndex = std::map<std::wstring, FontFile, std::less<>>;

std::vector<std::uint8_t> ReadFont(const std::filesystem::path& path) {
    constexpr std::uintmax_t maxBytes = 128ull * 1024 * 1024;
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || !size || size > maxBytes) return {};
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::vector<std::uint8_t> bytes(static_cast<size_t>(size));
    if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) return {};
    return bytes;
}

void AddDirectory(FontIndex& index, const std::filesystem::path& directory) {
    std::error_code error;
    std::vector<std::filesystem::path> files;
    for (std::filesystem::directory_iterator it(directory, std::filesystem::directory_options::skip_permission_denied, error), end;
         it != end && !error && files.size() < 8192; it.increment(error)) {
        const auto path = it->path();
        const auto ext = path.extension().wstring();
        if (_wcsicmp(ext.c_str(), L".ttf") == 0 || _wcsicmp(ext.c_str(), L".otf") == 0 ||
            _wcsicmp(ext.c_str(), L".ttc") == 0 || _wcsicmp(ext.c_str(), L".otc") == 0) files.push_back(path);
    }
    std::sort(files.begin(), files.end());
    for (const auto& file : files) {
        for (auto& face : rendering::NativeFont::Describe(ReadFont(file))) {
            auto [position, inserted] = index.try_emplace(std::move(face.family), FontFile{file, face.faceIndex, face.regular});
            if (!inserted && face.regular && !position->second.regular)
                position->second = {file, face.faceIndex, face.regular};
        }
    }
}

const FontIndex& InstalledFonts() {
    // 目录访问与字体元数据解析只在后台发生。字体列表与预览共用一次扫描。
    // Directory access and font metadata parsing stay in the background. The picker and previews share a single scan.
    static const FontIndex files = [] {
        FontIndex index;
        wchar_t windows[MAX_PATH]{};
        const auto size = GetWindowsDirectoryW(windows, MAX_PATH);
        if (size && size < MAX_PATH) AddDirectory(index, std::filesystem::path(windows) / L"Fonts");
        PWSTR local = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &local))) {
            std::filesystem::path path(local);
            CoTaskMemFree(local);
            AddDirectory(index, path / L"Microsoft" / L"Windows" / L"Fonts");
        }
        return index;
    }();
    return files;
}

SystemFontCatalog EnumerateFonts() {
    SystemFontCatalog families;
    const auto& index = InstalledFonts();
    families.reserve(index.size());
    for (const auto& entry : index) families.push_back(entry.first);
    return families;
}
}

void InitializeSystemFonts() {
    std::unique_lock lock(g_catalogMutex, std::try_to_lock);
    if (!lock.owns_lock() || g_catalog) return;
    g_catalog = SubmitBackgroundTask<SystemFontCatalog>(BackgroundLane::FontCatalog, BackgroundApartment::Mta, EnumerateFonts);
}

BackgroundTask<SystemFontCatalog> GetSystemFontCatalog() {
    std::unique_lock lock(g_catalogMutex, std::try_to_lock);
    return lock.owns_lock() ? g_catalog : BackgroundTask<SystemFontCatalog>{};
}

std::unique_ptr<rendering::NativeFont> OpenInstalledFont(std::wstring_view family) {
    const auto& index = InstalledFonts();
    const auto found = family.empty() ? index.begin() : index.find(family);
    if (found == index.end()) return {};
    return rendering::NativeFont::Open(ReadFont(found->second.path), found->second.faceIndex);
}
}
