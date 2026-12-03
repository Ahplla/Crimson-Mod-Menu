#include "cmm_file_browser.h"
#include <windows.h>
#include <algorithm>
#include <cctype>
#include <filesystem>

namespace cmm {
namespace {
std::filesystem::path FromUtf8(const std::string& text) {
    return std::filesystem::path(std::u8string(text.begin(), text.end()));
}
std::string Utf8Path(const std::filesystem::path& path) {
    const auto value = path.u8string();
    return {value.begin(), value.end()};
}

void ListDirectory(FileBrowserResult& result, const FileBrowserRequest& request) {
    std::vector<std::string> extensions;
    for (std::size_t pos = 0; pos < request.filter.size();) {
        const auto end = request.filter.find(';', pos);
        auto ext = request.filter.substr(pos, end == std::string::npos ? end : end - pos);
        std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (!ext.empty() && ext != "*" && ext != "*.*") {
            if (ext.front() == '*') ext.erase(0, 1);
            extensions.push_back(std::move(ext));
        }
        if (end == std::string::npos) break;
        pos = end + 1;
    }
    std::error_code error;
    const auto directory = FromUtf8(result.directory);
    if (!std::filesystem::is_directory(directory, error) || error) {
        result.error = FileBrowserError::Unavailable;
        return;
    }
    std::size_t scanned = 0;
    for (std::filesystem::directory_iterator it(directory, error), end; !error && it != end; it.increment(error)) {
        // 后台扫描仍限制工作量；达到上限时明确返回截断状态。
        // Bound background scanning too and explicitly report truncation when a limit is reached.
        if (result.entries.size() >= 512 || scanned >= 4096) { result.truncated = true; break; }
        ++scanned;
        std::error_code typeError;
        const bool isDirectory = it->is_directory(typeError);
        if (typeError) continue;
        if (!isDirectory) {
            if (request.mode == CRIMSON_FILE_SELECT_FOLDER) continue;
            auto ext = Utf8Path(it->path().extension());
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            if (!extensions.empty() && std::find(extensions.begin(), extensions.end(), ext) == extensions.end()) continue;
        }
        result.entries.push_back({Utf8Path(it->path().filename()), Utf8Path(it->path()), isDirectory});
    }
    if (error) result.error = FileBrowserError::Unavailable;
    std::sort(result.entries.begin(), result.entries.end(), [](const auto& a, const auto& b) {
        return a.directory != b.directory ? a.directory : a.name < b.name;
    });
}
}

FileBrowserResult ReadFileBrowser(FileBrowserRequest request) {
    FileBrowserResult result;
    result.operation = request.operation;
    result.pathEdit = request.pathEdit;
    result.editorText = request.editorText;
    result.directory = request.directory;
    std::error_code error;
    auto path = FromUtf8(request.path);
    if (request.operation == FileBrowserOperation::Open) {
        const DWORD drives = GetLogicalDrives();
        for (unsigned i = 0; i < 26; ++i)
            if (drives & (1u << i)) result.drives.push_back(std::string(1, static_cast<char>('A' + i)) + ":");
        std::filesystem::path directory;
        if (!path.empty()) {
            if (std::filesystem::is_directory(path, error)) directory = path;
            else if (path.has_parent_path() && std::filesystem::is_directory(path.parent_path(), error)) {
                directory = path.parent_path();
                result.fileName = Utf8Path(path.filename());
            }
        }
        if (directory.empty() && !request.initialDirectory.empty()) {
            const auto initial = FromUtf8(request.initialDirectory);
            if (std::filesystem::is_directory(initial, error)) directory = initial;
        }
        if (directory.empty()) directory = std::filesystem::current_path(error);
        result.directory = Utf8Path(directory);
    } else if (request.operation == FileBrowserOperation::Directory) {
        if (!path.empty() && path.is_relative()) path = FromUtf8(request.directory) / path;
        if (path.empty() || !std::filesystem::is_directory(path, error) || error) {
            result.error = FileBrowserError::Unavailable;
            return result;
        }
        path = std::filesystem::weakly_canonical(path, error);
        if (error) { result.error = FileBrowserError::Unavailable; return result; }
        result.directory = Utf8Path(path);
    } else if (request.operation == FileBrowserOperation::Select) {
        result.path = request.path;
        result.exists = std::filesystem::exists(path, error);
        if (error || (request.mode != CRIMSON_FILE_SAVE && !result.exists)) {
            result.error = FileBrowserError::Unavailable;
            return result;
        }
        result.selectedDirectory = result.exists && std::filesystem::is_directory(path, error);
        if (error || (request.mode == CRIMSON_FILE_SELECT_FOLDER && !result.selectedDirectory)) {
            result.error = FileBrowserError::Unavailable;
            return result;
        }
        if (!result.selectedDirectory) {
            const auto leaf = path.filename().wstring();
            if (leaf.empty() || leaf.find_first_of(L"<>:\"|?*") != std::wstring::npos || leaf.back() == L'.' || leaf.back() == L' ') {
                result.error = FileBrowserError::InvalidName;
            } else if (!std::filesystem::is_directory(path.parent_path(), error) || error) {
                result.error = FileBrowserError::Unavailable;
            }
            return result;
        }
        if (request.mode == CRIMSON_FILE_SELECT_FOLDER) return result;
        result.directory = request.path;
    }
    ListDirectory(result, request);
    return result;
}

}
