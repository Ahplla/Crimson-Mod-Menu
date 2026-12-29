// 疑似残留 INI 检测实现：直接解析目录内第三方 ASI/DLL 的 PE 导入表与只读数据段字符串，不依赖加载状态
// Suspected orphaned INI detector: parses PE imports and data-section strings directly from on-disk ASI/DLL files without relying on load state
#include "orphan_detector.h"

#include "bridge.h"

#include <windows.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwchar>
#include <unordered_map>

namespace cmm::ini_bridge {
namespace {

std::wstring LowerWideStr(std::wstring s) {
    for (auto& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}

std::string LowerAsciiStr(std::string s) {
    for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string WideToUtf8Simple(const std::wstring& w) {
    if (w.empty()) return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<std::size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring NormalizeWinPathLower(std::wstring path) {
    if (path.empty()) return {};
    wchar_t full[MAX_PATH]{};
    const DWORD len = GetFullPathNameW(path.c_str(), MAX_PATH, full, nullptr);
    if (len > 0 && len < MAX_PATH) path.assign(full, len);
    for (auto& c : path) {
        if (c == L'/') c = L'\\';
        else c = static_cast<wchar_t>(towlower(c));
    }
    return path;
}

std::string FileNameLowerUtf8(const std::wstring& path) {
    const auto sep = path.find_last_of(L"\\/");
    return LowerAsciiStr(WideToUtf8Simple(sep == std::wstring::npos ? path : path.substr(sep + 1)));
}

std::string StemLowerUtf8(const std::wstring& path) {
    const auto sep = path.find_last_of(L"\\/");
    const std::size_t begin = sep == std::wstring::npos ? 0 : sep + 1;
    const auto dot = path.find_last_of(L'.');
    const std::size_t count = (dot == std::wstring::npos || dot < begin) ? std::wstring::npos : (dot - begin);
    return LowerAsciiStr(WideToUtf8Simple(path.substr(begin, count)));
}

bool IsGenericIniIdentifier(const std::string& s) {
    return s == "general" || s == "settings" || s == "config" || s == "main" ||
           s == "options" || s == "common" || s == "default" || s == "enabled" ||
           s == "enable" || s == "active" || s == "version" || s == "debug";
}

bool IsFileOrIniImportName(const char* name) {
    if (!name) return false;
    return std::strstr(name, "PrivateProfile") != nullptr ||
           std::strstr(name, "CreateFile") != nullptr ||
           std::strstr(name, "NtCreateFile") != nullptr ||
           std::strstr(name, "NtOpenFile") != nullptr ||
           std::strstr(name, "ReadFile") != nullptr ||
           std::strcmp(name, "fopen") == 0 ||
           std::strcmp(name, "_wfopen") == 0 ||
           std::strcmp(name, "fopen_s") == 0 ||
           std::strcmp(name, "_wfopen_s") == 0;
}

// 判断是否为游戏原装或官方中间件 DLL（如显卡驱动 SDK、Steamworks、物理/压缩库），避免把它们当作模组扫描
// Check whether a DLL is an original game or official middleware binary (GPU SDKs, Steamworks, physics/compression) to avoid scanning it as a mod
bool IsOriginalGameOrMiddlewareDll(const std::wstring& pathLower) {
    const auto dot = pathLower.find_last_of(L'.');
    if (dot == std::wstring::npos || pathLower.substr(dot) != L".dll") return false;
    if (pathLower.find(L"reshade") != std::wstring::npos) return false;

    DWORD handle = 0;
    const DWORD verSize = GetFileVersionInfoSizeW(pathLower.c_str(), &handle);
    if (verSize > 0 && verSize <= 256u * 1024u) {
        std::vector<unsigned char> buf(verSize);
        if (GetFileVersionInfoW(pathLower.c_str(), 0, verSize, buf.data())) {
            struct LangCp { WORD lang; WORD cp; };
            LangCp* trans = nullptr;
            UINT transBytes = 0;
            const WORD lang = (VerQueryValueW(buf.data(), L"\\VarFileInfo\\Translation",
                                             reinterpret_cast<void**>(&trans), &transBytes) &&
                               transBytes >= sizeof(LangCp))
                ? trans[0].lang : 0x0409;
            const WORD cp = (trans && transBytes >= sizeof(LangCp)) ? trans[0].cp : 0x04B0;

            wchar_t subBlock[64]{};
            std::swprintf(subBlock, std::size(subBlock), L"\\StringFileInfo\\%04x%04x\\CompanyName", lang, cp);
            wchar_t* company = nullptr;
            UINT companyLen = 0;
            if (VerQueryValueW(buf.data(), subBlock, reinterpret_cast<void**>(&company), &companyLen) &&
                company && companyLen > 0) {
                const std::wstring compLower = LowerWideStr(std::wstring(company));
                static constexpr const wchar_t* kOfficialVendors[] = {
                    L"pearl abyss", L"nvidia", L"intel", L"advanced micro devices", L"amd",
                    L"valve", L"microsoft", L"rad game tools", L"epic games", L"audiokinetic",
                    L"bink", L"havok", L"fmod", L"crytek", L"unity", L"google",
                    L"openssl", L"vicon", L"manus"
                };
                for (const wchar_t* vendor : kOfficialVendors) {
                    if (compLower.find(vendor) != std::wstring::npos) return true;
                }
            }
        }
    }
    return false;
}

std::size_t RvaToFileOffset(const IMAGE_SECTION_HEADER* sections, WORD numSections, DWORD rva, std::size_t fileSize) {
    for (WORD i = 0; i < numSections; ++i) {
        const DWORD va = sections[i].VirtualAddress;
        const DWORD span = std::max(sections[i].Misc.VirtualSize, sections[i].SizeOfRawData);
        if (rva >= va && rva < va + span) {
            const std::size_t off = static_cast<std::size_t>(rva - va) + sections[i].PointerToRawData;
            return off < fileSize ? off : SIZE_MAX;
        }
    }
    return SIZE_MAX;
}

void AppendPrintableRuns(const unsigned char* data, std::size_t sz, std::size_t maxBlobBytes, std::string& outBlob) {
    std::string run;
    for (std::size_t i = 0; i < sz && outBlob.size() < maxBlobBytes; ++i) {
        const unsigned char b = data[i];
        if (b >= 0x20 && b <= 0x7E) {
            run.push_back(static_cast<char>(std::tolower(b)));
        } else {
            if (run.size() >= 4) {
                outBlob.append(run);
                outBlob.push_back('\n');
            }
            run.clear();
        }
    }
    if (run.size() >= 4 && outBlob.size() < maxBlobBytes) {
        outBlob.append(run);
        outBlob.push_back('\n');
    }
    run.clear();
    for (std::size_t i = 0; i + 1 < sz && outBlob.size() < maxBlobBytes; i += 2) {
        const unsigned char lo = data[i];
        const unsigned char hi = data[i + 1];
        if (hi == 0 && lo >= 0x20 && lo <= 0x7E) {
            run.push_back(static_cast<char>(std::tolower(lo)));
        } else {
            if (run.size() >= 4) {
                outBlob.append(run);
                outBlob.push_back('\n');
            }
            run.clear();
        }
    }
    if (run.size() >= 4 && outBlob.size() < maxBlobBytes) {
        outBlob.append(run);
        outBlob.push_back('\n');
    }
}

void EnumerateBinariesInDir(const std::wstring& dir, std::vector<std::wstring>& out) {
    if (dir.empty()) return;
    for (const wchar_t* ext : {L"\\*.asi", L"\\*.dll"}) {
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW((dir + ext).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            out.push_back(dir + L"\\" + data.cFileName);
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
}

} // namespace

bool OrphanDetector::ExtractFromFile(const std::wstring& path, ModuleStrings& out) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER szLi{};
    if (!GetFileSizeEx(file, &szLi) || szLi.QuadPart <= 0 || szLi.QuadPart > 64LL * 1024LL * 1024LL) {
        CloseHandle(file);
        return false;
    }
    const std::size_t fileSize = static_cast<std::size_t>(szLi.QuadPart);
    std::vector<unsigned char> bytes(fileSize);
    DWORD totalRead = 0;
    while (totalRead < fileSize) {
        DWORD chunk = 0;
        if (!ReadFile(file, bytes.data() + totalRead, static_cast<DWORD>(fileSize - totalRead), &chunk, nullptr) || chunk == 0) {
            break;
        }
        totalRead += chunk;
    }
    CloseHandle(file);
    if (totalRead < sizeof(IMAGE_DOS_HEADER)) return false;

    const unsigned char* base = bytes.data();
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        static_cast<std::size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > totalRead) {
        return false;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const WORD numSec = nt->FileHeader.NumberOfSections;
    const auto* sec = IMAGE_FIRST_SECTION(nt);
    if (reinterpret_cast<const unsigned char*>(sec + numSec) > base + totalRead) return false;

    // 1. 解析 PE 导入表（IAT）判断是否具备文件或 INI 读取能力
    // 1. Parse PE Import Directory to check whether the binary imports file or INI reading APIs
    if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
        const auto& impDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
        if (impDir.VirtualAddress != 0) {
            const std::size_t impOff = RvaToFileOffset(sec, numSec, impDir.VirtualAddress, totalRead);
            if (impOff != SIZE_MAX) {
                for (std::size_t d = impOff; d + sizeof(IMAGE_IMPORT_DESCRIPTOR) <= totalRead; d += sizeof(IMAGE_IMPORT_DESCRIPTOR)) {
                    const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + d);
                    if (desc->Name == 0) break;
                    const DWORD thunkRva = desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk;
                    const std::size_t thunkOff = thunkRva ? RvaToFileOffset(sec, numSec, thunkRva, totalRead) : SIZE_MAX;
                    if (thunkOff == SIZE_MAX) continue;
                    for (std::size_t t = thunkOff; t + sizeof(IMAGE_THUNK_DATA64) <= totalRead; t += sizeof(IMAGE_THUNK_DATA64)) {
                        const auto* thunk = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + t);
                        if (thunk->u1.AddressOfData == 0) break;
                        if (IMAGE_SNAP_BY_ORDINAL64(thunk->u1.Ordinal)) continue;
                        const std::size_t nameOff = RvaToFileOffset(sec, numSec, static_cast<DWORD>(thunk->u1.AddressOfData), totalRead);
                        if (nameOff == SIZE_MAX || nameOff + 3 >= totalRead) continue;
                        const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + nameOff);
                        const char* sym = byName->Name;
                        const std::size_t maxLen = totalRead - (nameOff + offsetof(IMAGE_IMPORT_BY_NAME, Name));
                        if (std::memchr(sym, '\0', maxLen) && IsFileOrIniImportName(sym)) {
                            out.hasFileOrIniImports = true;
                            break;
                        }
                    }
                    if (out.hasFileOrIniImports) break;
                }
            }
        }
    }

    // 2. 提取数据段可读字符串
    // 2. Extract printable strings from PE data sections
    constexpr std::size_t kMaxBlobBytes = 4u * 1024u * 1024u;
    out.textBlob.reserve(std::min<std::size_t>(kMaxBlobBytes, 256u * 1024u));
    for (WORD s = 0; s < numSec && out.textBlob.size() < kMaxBlobBytes; ++s) {
        const DWORD ch = sec[s].Characteristics;
        if ((ch & IMAGE_SCN_MEM_READ) == 0 || (ch & IMAGE_SCN_MEM_DISCARDABLE) != 0) continue;
        if ((ch & IMAGE_SCN_CNT_CODE) != 0 && (ch & IMAGE_SCN_CNT_INITIALIZED_DATA) == 0) continue;
        const std::size_t rawOff = sec[s].PointerToRawData;
        const std::size_t rawSize = sec[s].SizeOfRawData;
        if (rawOff == 0 || rawSize == 0 || rawOff >= totalRead) continue;
        const std::size_t avail = std::min(rawSize, totalRead - rawOff);
        AppendPrintableRuns(base + rawOff, avail, kMaxBlobBytes, out.textBlob);
    }
    return true;
}

void OrphanDetector::Refresh(const std::wstring& rootDir) {
    // 按路径 + 修改时间 + 文件大小缓存扫描结果，避免每轮重复读取磁盘 PE
    // Cache scan results by path + write time + file size to avoid re-reading on-disk PEs every tick
    static std::unordered_map<std::wstring, ModuleStrings> s_cache;

    m_modules.clear();
    if (rootDir.empty()) return;

    HMODULE selfMod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&OrphanDetector::ExtractFromFile), &selfMod);
    wchar_t selfBuf[MAX_PATH]{};
    const DWORD selfLen = selfMod ? GetModuleFileNameW(selfMod, selfBuf, MAX_PATH) : 0;
    const std::wstring selfPathLower = selfLen > 0 ? NormalizeWinPathLower(std::wstring(selfBuf, selfLen)) : L"";

    std::vector<std::wstring> binaries;
    EnumerateBinariesInDir(rootDir, binaries);
    EnumerateBinariesInDir(rootDir + L"\\scripts", binaries);
    EnumerateBinariesInDir(rootDir + L"\\plugins", binaries);

    for (const auto& rawPath : binaries) {
        const std::wstring pathLower = NormalizeWinPathLower(rawPath);
        if (pathLower.empty() || (!selfPathLower.empty() && pathLower == selfPathLower)) continue;
        if (IsOriginalGameOrMiddlewareDll(pathLower)) continue;

        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (!GetFileAttributesExW(rawPath.c_str(), GetFileExInfoStandard, &fad)) continue;
        const unsigned long long writeTime =
            (static_cast<unsigned long long>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
            fad.ftLastWriteTime.dwLowDateTime;
        const unsigned long long fileSize =
            (static_cast<unsigned long long>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;

        auto it = s_cache.find(pathLower);
        if (it == s_cache.end() || it->second.writeTime != writeTime || it->second.fileSize != fileSize) {
            ModuleStrings ms;
            ms.pathLower = pathLower;
            ms.stemLower = StemLowerUtf8(pathLower);
            ms.writeTime = writeTime;
            ms.fileSize = fileSize;
            ExtractFromFile(rawPath, ms);
            it = s_cache.insert_or_assign(pathLower, std::move(ms)).first;
        }
        m_modules.push_back(it->second);
    }
}

bool OrphanDetector::IsOrphaned(const BridgeMod& mod, bool hasExplicitMeta) const {
    // 规则 1：显式带有 ;@mod 元数据或 .inimeta 侧卡 / 内嵌元数据，视为明确配置，不当作残留
    // Rule 1: explicit ;@mod metadata or .inimeta sidecar / embedded metadata is treated as active
    if (hasExplicitMeta || !mod.analysis.meta.iniFile.empty()) return false;

    const std::string iniFileLower = FileNameLowerUtf8(mod.iniPath);
    const std::string iniStemLower = LowerAsciiStr(mod.iniBaseName);
    const auto dotPos = iniStemLower.find('.');
    const std::string iniPrimaryStem = (dotPos != std::string::npos && dotPos > 0)
        ? iniStemLower.substr(0, dotPos)
        : std::string{};

    // 规则 2：同名的第三方 ASI/DLL 存在于扫描目录中
    // Rule 2: a matching third-party ASI/DLL stem exists in the scanned directories
    for (const auto& m : m_modules) {
        if (!iniStemLower.empty() && m.stemLower == iniStemLower) return false;
        if (!iniPrimaryStem.empty() && m.stemLower == iniPrimaryStem) return false;
    }

    // 规则 3：目录内第三方 ASI/DLL 的 PE 字符串引用了该 INI 文件名或特征键
    // Rule 3: a third-party ASI/DLL's PE strings reference the INI filename or distinctive section/key signatures
    std::vector<std::string> signatures;
    for (const auto& key : mod.analysis.keys) {
        const std::string secLower = LowerAsciiStr(key.section);
        const std::string keyLower = LowerAsciiStr(key.key);
        if (secLower.size() >= 6 && !IsGenericIniIdentifier(secLower)) {
            if (std::find(signatures.begin(), signatures.end(), secLower) == signatures.end()) {
                signatures.push_back(secLower);
            }
        }
        if (keyLower.size() >= 6 && !IsGenericIniIdentifier(keyLower)) {
            if (std::find(signatures.begin(), signatures.end(), keyLower) == signatures.end()) {
                signatures.push_back(keyLower);
            }
        }
        if (signatures.size() >= 8) break;
    }

    for (const auto& m : m_modules) {
        if (!iniFileLower.empty() && m.textBlob.find(iniFileLower) != std::string::npos) {
            return false;
        }
        if (m.hasFileOrIniImports && signatures.size() >= 2) {
            int hits = 0;
            for (const auto& sig : signatures) {
                if (m.textBlob.find(sig) != std::string::npos) {
                    if (++hits >= 2) return false;
                }
            }
        }
    }

    return true;
}

} // namespace cmm::ini_bridge
