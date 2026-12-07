#include "bridge_installer.h"
#include "cmm_bsx_bridge_payload.h"
#include <miniz.h>
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <cstring>
#include <string>
#include <vector>

#pragma comment(lib, "bcrypt.lib")

namespace cmm::bsx_lua {
namespace {

// 使用 Windows CNG 计算内存数据的 SHA-256 小写十六进制字符串（无外部进程、杀软友好）
// Compute lowercase hex SHA-256 using Windows CNG without external processes (antivirus-friendly)
bool ComputeSha256Hex(const std::uint8_t* data, std::size_t size, std::string& outHex) noexcept {
    BCRYPT_ALG_HANDLE alg = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) {
        return false;
    }
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD hashLen = 0;
    DWORD cbData = 0;
    bool ok = false;
    if (BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLen), sizeof(hashLen), &cbData, 0) == 0 &&
        hashLen == 32 &&
        BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        if (BCryptHashData(hash, const_cast<PUCHAR>(data), static_cast<ULONG>(size), 0) == 0) {
            std::array<std::uint8_t, 32> digest{};
            if (BCryptFinishHash(hash, digest.data(), static_cast<ULONG>(digest.size()), 0) == 0) {
                static constexpr char kHex[] = "0123456789abcdef";
                outHex.resize(64);
                for (std::size_t i = 0; i < digest.size(); ++i) {
                    outHex[i * 2] = kHex[(digest[i] >> 4) & 0x0f];
                    outHex[i * 2 + 1] = kHex[digest[i] & 0x0f];
                }
                ok = true;
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

// 通过标准 Win32 API 读取现有文件并校验其大小与 SHA-256 是否已完全匹配
// Read an existing file via standard Win32 APIs and verify whether its size and SHA-256 already match
bool ExistingFileMatchesSha256(const std::filesystem::path& path,
                               std::size_t expectedSize,
                               const char* expectedHex) noexcept {
    const HANDLE file = CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER fileSize{};
    bool matched = false;
    if (GetFileSizeEx(file, &fileSize) &&
        fileSize.QuadPart >= 0 &&
        static_cast<std::uint64_t>(fileSize.QuadPart) == expectedSize) {
        std::vector<std::uint8_t> buf(expectedSize);
        DWORD totalRead = 0;
        bool readOk = true;
        while (totalRead < expectedSize) {
            DWORD chunk = 0;
            if (!ReadFile(file, buf.data() + totalRead,
                          static_cast<DWORD>(expectedSize - totalRead), &chunk, nullptr) ||
                chunk == 0) {
                readOk = false;
                break;
            }
            totalRead += chunk;
        }
        std::string actualHex;
        if (readOk && ComputeSha256Hex(buf.data(), buf.size(), actualHex)) {
            matched = (actualHex == expectedHex);
        }
    }
    CloseHandle(file);
    return matched;
}

// 通过临时文件 + 落盘刷新 + 原子替换写入 DLL，避免部分写入或损坏
// Write the DLL via a temp file, flush buffers, and atomic replace to avoid partial writes
bool WriteFileAtomically(const std::filesystem::path& targetPath,
                         const std::uint8_t* data,
                         std::size_t size) noexcept {
    auto tempPath = targetPath;
    tempPath += L".tmp";
    const HANDLE file = CreateFileW(
        tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    std::size_t writtenTotal = 0;
    bool writeOk = true;
    while (writtenTotal < size) {
        DWORD chunk = 0;
        if (!WriteFile(file, data + writtenTotal,
                       static_cast<DWORD>(size - writtenTotal), &chunk, nullptr) ||
            chunk == 0) {
            writeOk = false;
            break;
        }
        writtenTotal += chunk;
    }
    if (writeOk) {
        FlushFileBuffers(file);
    }
    CloseHandle(file);
    if (!writeOk || !MoveFileExW(tempPath.c_str(), targetPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        DeleteFileW(tempPath.c_str());
        return false;
    }
    return true;
}

} // namespace

BridgeInstallStatus EnsureBsxBridgeInstalled(const std::filesystem::path& gameBinDir) noexcept {
    try {
        if (gameBinDir.empty()) return BridgeInstallStatus::BxsNotPresent;
        std::error_code ec;
        const auto pluginsDir = gameBinDir / L"BSX" / L"plugins";
        // 仅在玩家已安装 BSX 且 BSX/plugins 目录存在时介入，绝不主动创建 BSX 目录
        // Intervene only when the player has BSX installed and BSX/plugins exists; never create BSX directories unprompted
        if (!std::filesystem::exists(pluginsDir, ec) || !std::filesystem::is_directory(pluginsDir, ec)) {
            return BridgeInstallStatus::BxsNotPresent;
        }

        const auto targetPath = pluginsDir / L"CrimsonModMenu.BsxBridge.dll";
        if (ExistingFileMatchesSha256(
                targetPath,
                generated::kBsxBridgeUncompressedSize,
                generated::kBsxBridgeSha256)) {
            return BridgeInstallStatus::AlreadyUpToDate;
        }

        // 在内存中通过内置 miniz 解压原始 Deflate 数据，并先校验 SHA-256 再写入磁盘
        // Decompress raw Deflate payload in memory via built-in miniz and verify SHA-256 before writing to disk
        std::vector<std::uint8_t> decompressed(generated::kBsxBridgeUncompressedSize);
        mz_stream stream{};
        stream.next_in = generated::kBsxBridgeCompressedBytes;
        stream.avail_in = static_cast<unsigned int>(generated::kBsxBridgeCompressedSize);
        stream.next_out = decompressed.data();
        stream.avail_out = static_cast<unsigned int>(decompressed.size());
        if (mz_inflateInit2(&stream, -MZ_DEFAULT_WINDOW_BITS) != MZ_OK) {
            return BridgeInstallStatus::WriteBusyOrFailed;
        }
        const int inflateStatus = mz_inflate(&stream, MZ_FINISH);
        const std::size_t outLen = static_cast<std::size_t>(stream.total_out);
        mz_inflateEnd(&stream);
        if (inflateStatus != MZ_STREAM_END || outLen != generated::kBsxBridgeUncompressedSize) {
            return BridgeInstallStatus::WriteBusyOrFailed;
        }

        std::string actualHex;
        if (!ComputeSha256Hex(decompressed.data(), decompressed.size(), actualHex) ||
            actualHex != generated::kBsxBridgeSha256) {
            return BridgeInstallStatus::WriteBusyOrFailed;
        }

        return WriteFileAtomically(targetPath, decompressed.data(), decompressed.size())
            ? BridgeInstallStatus::Installed
            : BridgeInstallStatus::WriteBusyOrFailed;
    } catch (...) {
        return BridgeInstallStatus::WriteBusyOrFailed;
    }
}

BridgeInstallStatus EnsureBsxBridgeInstalledForCurrentModule() noexcept {
    HMODULE self = nullptr;
    if (!GetModuleHandleExW(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&EnsureBsxBridgeInstalledForCurrentModule),
            &self) ||
        !self) {
        return BridgeInstallStatus::BxsNotPresent;
    }
    std::array<wchar_t, 32768> path{};
    const DWORD len = GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size()));
    if (len == 0 || len >= path.size()) {
        return BridgeInstallStatus::BxsNotPresent;
    }
    return EnsureBsxBridgeInstalled(std::filesystem::path(path.data()).parent_path());
}

} // namespace cmm::bsx_lua
