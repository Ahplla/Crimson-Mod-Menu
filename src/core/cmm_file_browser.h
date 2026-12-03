#pragma once
#include "crimson_mod_menu_api.h"
#include <string>
#include <vector>

namespace cmm {

enum class FileBrowserOperation { Open, List, Directory, Select };
enum class FileBrowserError { None, Unavailable, InvalidName };
struct FileBrowserRequest {
    FileBrowserOperation operation = FileBrowserOperation::List;
    std::string directory, path, initialDirectory, filter;
    unsigned mode = CRIMSON_FILE_OPEN;
    bool pathEdit = false;
    std::string editorText;
};
struct FileBrowserIoEntry {
    std::string name, path;
    bool directory = false;
};
struct FileBrowserResult {
    FileBrowserOperation operation = FileBrowserOperation::List;
    FileBrowserError error = FileBrowserError::None;
    std::string directory, fileName, path;
    std::vector<std::string> drives;
    std::vector<FileBrowserIoEntry> entries;
    bool selectedDirectory = false, exists = false, truncated = false;
    bool pathEdit = false;
    std::string editorText;
};

// 仅从后台任务调用；所有输入和输出均持有数据，不访问控制器或 UI 状态。
// Call only from a background task; all inputs and outputs own their data without accessing the controller or UI state.
FileBrowserResult ReadFileBrowser(FileBrowserRequest request);

}
