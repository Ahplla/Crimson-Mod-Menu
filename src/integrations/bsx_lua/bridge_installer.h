#pragma once

#include <filesystem>

// 本文件：检测到 BSX 插件目录时，以杀软友好方式内存解压并校验 SHA-256 后安装配套外部菜单状态桥接 DLL
// This file: antivirus-friendly in-memory decompression, SHA-256 verification, and atomic installation of the companion external-menu bridge DLL when BSX plugins directory is present

namespace cmm::bsx_lua {

// 安装结果状态
// Installation outcome status
enum class BridgeInstallStatus {
    BxsNotPresent = 0,
    AlreadyUpToDate,
    Installed,
    WriteBusyOrFailed
};

// 检测游戏目录下的 BSX/plugins 是否存在；存在时校对哈希并在缺失或过期时解压安装配套桥接 DLL
// Detect whether BSX/plugins exists under the game root; verify SHA-256 and decompress-install the companion bridge DLL only if missing or outdated
BridgeInstallStatus EnsureBsxBridgeInstalled(const std::filesystem::path& gameBinDir) noexcept;

// 获取当前模块（CrimsonModMenu.asi）所在目录并在检测到 BSX 时安装配套桥接 DLL
// Resolve the directory containing the current module and install the companion bridge DLL when BSX is present
BridgeInstallStatus EnsureBsxBridgeInstalledForCurrentModule() noexcept;

} // namespace cmm::bsx_lua
