// 验证归档异步加载、旧会话隔离和真实字形回退。
// Verify asynchronous archive loading, stale-session isolation and real glyph fallback.
#include "overlay/cmm_font_loader.h"
#include "overlay/cmm_font_stack.h"
#include "core/cmm_background_task.h"
#include "bridge/cmm_i18n.h"
#include <cstdio>
#include <thread>

#define FONT_EXPECT(x) do { if (!(x)) { std::printf("[FAIL] Fonts line %d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {
// 等待加载器的完成信号：IsReady 轮询后台任务的状态，这里只是把它折成同步等待。
// 上界只是防止死锁的安全网，不是等待的依据；空闲机器上归档索引约一秒内完成，
// 而 Shutdown 后重新 Initialize 会与同一字体通道里尚未结束的上一个任务重叠，所以负载下可能更久。
// Wait on the loader's completion signal: IsReady polls the background task status and this only folds that into
// a synchronous wait. The upper bound is a deadlock safety net, not the reason for waiting; archive indexing
// finishes in about a second on an idle machine, but a re-Initialize after Shutdown overlaps the previous task
// still running on the same font lane, so it takes longer under load.
bool AwaitFonts() {
    const auto started = GetTickCount64();
    while (!cmm::FontLoader::Instance().IsReady()) {
        if (GetTickCount64() - started > 60000) {
            auto& fonts = cmm::FontLoader::Instance();
            const auto elapsed = GetTickCount64() - started;
            const auto family = fonts.ResolveFontFamilyForLanguage("eng");
            std::printf("[FAIL] Fonts: loader not ready after %llu ms (font lane busy=%d, indexed=%zu, family=%ls)\n",
                static_cast<unsigned long long>(elapsed),
                cmm::IsBackgroundLaneBusy(cmm::BackgroundLane::GameFont) ? 1 : 0,
                fonts.GetLoadedGameFontCount(), family.c_str());
            return false;
        }
        Sleep(1);
    }
    return true;
}
}

int TestGameFontFallbacks() {
    auto& fonts = cmm::FontLoader::Instance();
    fonts.Shutdown();
    const std::filesystem::path root(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Crimson Desert");
    std::error_code error;
    const bool hasGame = std::filesystem::exists(root / L"0012" / L"0.pamt", error);
    const auto start = GetTickCount64();
    fonts.Initialize(nullptr, hasGame ? root : std::filesystem::path{});
    FONT_EXPECT(GetTickCount64() - start < 250);
    const auto pendingFamily = fonts.ResolveFontFamilyForLanguage("eng");
    FONT_EXPECT(pendingFamily.empty() || fonts.IsReady());
    FONT_EXPECT(AwaitFonts());
    if (hasGame) {
        fonts.ResolveFontFamilyForLanguage("eng");
        FONT_EXPECT(fonts.GetLoadedGameFontCount() >= cmm::I18nManager::GetSupportedLanguages().size() - 1);
        for (const auto& language : cmm::I18nManager::GetSupportedLanguages()) {
            if (std::string_view(language.code) == "Auto") continue;
            const auto family = fonts.ResolveFontFamilyForLanguage(language.code);
            FONT_EXPECT(!family.empty());
            // 绘制栈先放游戏字体，再以语言兜底族与 Segoe UI 收尾；每种主语言都要能显示其他语言的代表字符。
            // The drawing stack holds the game fonts first, then the language fallback family and Segoe UI; every primary
            // language must render representative characters of the other languages.
            // 缓存返回共享引用：语言切换或字体重载淘汰条目时，这里持有的栈仍然有效。
            // The cache returns a shared reference, so this held stack survives an eviction on a language switch or
            // font reload.
            const auto stack = cmm::FontStackCache::Instance().Get(language.code);
            FONT_EXPECT(stack && stack->Size() > 0);
            for (const std::uint32_t sample : {0x4E2Du, 0x7E41u, 0x41u, 0xD55Cu, 0x3042u, 0xC4u, 0x153u, 0xF1u,
                                               0xE3u, 0x416u, 0xE8u, 0x142u, 0x11Fu, 0x639u}) {
                unsigned fontIndex = 0;
                std::uint32_t glyphIndex = 0;
                FONT_EXPECT(stack->Resolve(sample, fontIndex, glyphIndex));
                if (std::string_view(language.code) == "eng")
                    std::printf("[FONT] U+%04X -> face %u\n", static_cast<unsigned>(sample), fontIndex);
            }
        }
        fonts.ResolveFontFamilyForLanguage("eng");
        // 关闭后调用方持有的字体字节快照仍能创建字体面。
        // Byte snapshots held by callers can still create faces after shutdown.
        const auto heldSources = fonts.GetGameFontSources("eng");
        FONT_EXPECT(!heldSources.empty() && heldSources.front() && !heldSources.front()->empty());
        fonts.Shutdown();
        FONT_EXPECT(cmm::rendering::NativeFont::Open(*heldSources.front()) != nullptr);
    }
    fonts.Shutdown();
    fonts.Initialize(nullptr, root / L"cmm-nonexistent-test-root");
    fonts.Shutdown();
    fonts.Initialize(nullptr);
    FONT_EXPECT(AwaitFonts());
    FONT_EXPECT(fonts.GetLoadedGameFontCount() == 0);
    FONT_EXPECT(fonts.GetGameFontSources("eng").empty());
    FONT_EXPECT(fonts.ResolveFontFamilyForLanguage("eng") == L"Segoe UI");
    std::printf("[PASS] TestGameFontFallbacks%s\n", hasGame ? " (real game archives)" : " (archives unavailable)");
    return 0;
}
