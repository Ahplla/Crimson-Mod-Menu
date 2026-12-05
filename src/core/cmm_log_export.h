#pragma once

#include <windows.h>
#include <filesystem>

namespace cmm {

enum class LogExportResult { Saved, Empty, Failed };
LogExportResult WriteLogArchive(const std::filesystem::path& root, const std::filesystem::path& destination);
LogExportResult ExportSupportLogs(HMODULE module);

}