#pragma once

#include "core/cmm_log.h"
#include <windows.h>

#include <cstdint>
#include <atomic>
#include <filesystem>
#include <mutex>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

// 本文件：FontLoader 原生内存字体加载器声明 —— 运行时从游戏 PAMT/PAZ 归档解压字体，并交给 FreeType 使用。
// This file declares the FontLoader native memory font loader, which extracts fonts from game PAMT/PAZ archives and supplies them to FreeType.

namespace cmm {

// 运行时从游戏 PAMT/PAZ 归档直接解压到内存的原生字体加载器（绝不复制字体文件到磁盘）
// Native font loader that decompresses fonts from the game's PAMT/PAZ archives directly into memory at runtime (never writes font files to disk)
class FontLoader {
public:
    // 单例访问器
    // Singleton accessor
    static FontLoader& Instance();

    // 初始化后台归档加载；调用线程不读取游戏文件。
    // Initialize background archive loading without reading game files on the calling thread.
    bool Initialize(HMODULE selfModule, const std::filesystem::path& gameRootOverride = {});
    // 关闭并释放全部内存字体
    // Shut down and release all in-memory fonts
    void Shutdown();

    // 请求指定语言字体；后台结果就绪前返回空串，调用方延后首次绘制。
    // Request the language font; return empty before readiness so callers defer the first draw.
    std::wstring ResolveFontFamilyForLanguage(const std::string& langCode);
    bool IsReady();

    // 原子复制当前已加载游戏字体的族名；不触发解包或系统回退。
    // Atomically copy the loaded game font's family name without extraction or system fallback.
    // 旧字体集槽位保持为空指针（DirectWrite 字体集已移除）。
    // The legacy collection slot stays null (the DirectWrite collection is gone).
    bool CopyGameFont(wchar_t* family, uint32_t capacity, void** collection) const;
    // 后台预览复制字体字节，避免持有宿主字体集合或依赖宿主关闭后的内存。
    // Background previews copy font bytes without retaining host collections or depending on memory after host shutdown.
    bool CopyGameFontBytes(std::wstring& family, std::vector<std::uint8_t>& bytes, const std::string& language = {}) const;
    // 共享菜单的游戏字体回退顺序，快照保持归档数据有效。
    // Share the menu's game-font fallback order. The snapshot retains the archive data.
    using GameFontSources = std::vector<std::shared_ptr<const std::vector<std::uint8_t>>>;
    GameFontSources GetGameFontSources(const std::string& language) const;
    uint64_t GameFontRevision() const { return m_revision.load(std::memory_order_acquire); }

    // 获取当前活动语言的兜底系统字体族名
    // Get the fallback system font family name for the given language code
    std::wstring GetFallbackFontFamily(const std::string& langCode) const;

    // 诊断信息：已成功从游戏归档加载到内存的字体数量
    // Diagnostics: number of fonts successfully loaded into memory from the game archive
    std::size_t GetLoadedGameFontCount() const;

private:
    struct AsyncState;
    std::shared_ptr<AsyncState> m_async;
    void PollFontTask();
    bool InitializeWorker(HMODULE selfModule, const std::filesystem::path& root);
    FontLoader() = default;
    // 进程直接退出时跳过 Shutdown()，避免在加载器锁内等待工作线程退出
    // Skip Shutdown() during process termination to avoid joining worker threads under the loader lock
    ~FontLoader() { if (!IsProcessTerminating()) Shutdown(); }

    // 游戏归档中的单个字体条目索引记录
    // Index record of one font entry inside a game archive
    struct FontArchiveEntry {
        std::uint32_t pazIndex = 0;
        std::uint32_t offset = 0;
        std::uint32_t compressedSize = 0;
        std::uint32_t originalSize = 0;
        std::uint32_t flags = 0;
        std::filesystem::path archiveDirectory;
    };

    // 一份已加载到内存并由 FreeType 字体栈读取的字体数据。
    // Font data loaded into memory and consumed by the FreeType font stack.
    struct LoadedMemoryFont {
        std::vector<std::uint8_t> ttfBytes;
        std::wstring              familyName;
    };

    // 扫描游戏根目录，建立 ui/fonts 资源路径 -> 归档条目的索引
    // Scan the game root and build the ui/fonts resource path -> archive entry index
    bool IndexGameFontArchives();
    // 从归档中解压出指定资源路径的原始字节
    // Decompress the raw bytes of the given resource path from an archive
    bool LoadFontFromArchive(const std::string& resourcePath, std::vector<std::uint8_t>* outBytes) const;
    // 保存字体字节并通过 FreeType 解析字体族名。
    // Store font bytes and resolve the family name through FreeType.
    bool StoreMemoryFont(const std::string& cacheKey, std::vector<std::uint8_t>&& ttfBytes, std::wstring* outFamily);

    mutable std::mutex                                     m_mutex;
    std::atomic<uint64_t>                                  m_revision{1};
    // 游戏根目录
    // Game root directory
    std::filesystem::path                                  m_gameRoot;
    // 资源路径 -> 归档条目
    // Resource path -> archive entry
    std::unordered_map<std::string, FontArchiveEntry>      m_archiveEntries;
    // 缓存键 -> 已加载字体
    // Cache key -> loaded font
    std::unordered_map<std::string, LoadedMemoryFont>      m_loadedFonts;
    // 是否已完成初始化
    // Whether initialization has completed
    bool                                                   m_initialized = false;
};

} // namespace cmm
