#pragma once

// 文件用途：扫描目录中的第三方 ASI/DLL 二进制，判断 INI 配置是否被实际引用以过滤疑似残留 INI
// File purpose: scan third-party ASI/DLL binaries in mod directories to determine whether an INI config is referenced and filter suspected orphaned INIs

#include <string>
#include <vector>

namespace cmm::ini_bridge {

struct BridgeMod;

// 目录内 ASI/DLL 二进制扫描快照（不依赖进程加载顺序与运行时加载状态）
// Snapshot of on-disk ASI/DLL binary scans in mod directories (independent of load order and runtime load state)
class OrphanDetector {
public:
    // 刷新目标目录（bin64 及 scripts/plugins）下的非官方 ASI/DLL 扫描缓存
    // Refresh scan cache for non-official ASI/DLL binaries under rootDir (and scripts/plugins)
    void Refresh(const std::wstring& rootDir);

    // 判断指定 INI 模组是否为疑似残留（无显式元数据，且目录下无同名或引用该 INI 的 ASI/DLL）
    // Check whether the given INI mod is suspected to be orphaned (no explicit metadata and no matching or referencing ASI/DLL)
    bool IsOrphaned(const BridgeMod& mod, bool hasExplicitMeta) const;

    // 调试与测试辅助：返回本次刷新保留扫描的第三方 ASI/DLL 数量
    // Diagnostic & test helper: return the number of inspected third-party ASI/DLL binaries
    std::size_t InspectedBinaryCount() const noexcept { return m_modules.size(); }

private:
    struct ModuleStrings {
        std::wstring pathLower;
        std::string stemLower;
        unsigned long long writeTime = 0;
        unsigned long long fileSize = 0;
        bool hasFileOrIniImports = false;
        // 将 ASCII 与 UTF-16LE 文本统一折叠为小写 ASCII 缓冲，便于快速检索文件名与节/键特征
        // Folded lowercase ASCII buffer combining ASCII and UTF-16LE runs for fast filename and section/key lookup
        std::string textBlob;
    };

    std::vector<ModuleStrings> m_modules;

    static bool ExtractFromFile(const std::wstring& path, ModuleStrings& out);
};

} // namespace cmm::ini_bridge
