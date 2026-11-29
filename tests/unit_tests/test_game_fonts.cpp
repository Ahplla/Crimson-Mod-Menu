// 验证归档异步加载、旧会话隔离和真实字形回退。
// Verify asynchronous archive loading, stale-session isolation and real glyph fallback.
#include "overlay/cmm_font_loader.h"
#include "core/cmm_background_task.h"
#include "bridge/cmm_i18n.h"
#include <cstdio>
#include <thread>

#define FONT_EXPECT(x) do { if (!(x)) { std::printf("[FAIL] Fonts line %d: %s\n", __LINE__, #x); return 1; } } while (false)

namespace {
bool AwaitFonts() {
    const auto started = GetTickCount64();
    while (!cmm::FontLoader::Instance().IsReady()) {
        if (GetTickCount64() - started > 15000) return false;
        Sleep(1);
    }
    return true;
}

struct TextSource final : IDWriteTextAnalysisSource {
    std::wstring text;
    explicit TextSource(std::wstring value) : text(std::move(value)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** result) override {
        if (!result) return E_POINTER;
        *result = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(IDWriteTextAnalysisSource)) return E_NOINTERFACE;
        *result = static_cast<IDWriteTextAnalysisSource*>(this); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetTextAtPosition(UINT32 position, const WCHAR** value, UINT32* length) override {
        *value = position < text.size() ? text.data() + position : nullptr;
        *length = position < text.size() ? static_cast<UINT32>(text.size() - position) : 0; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetTextBeforePosition(UINT32 position, const WCHAR** value, UINT32* length) override {
        *length = (std::min)(position, static_cast<UINT32>(text.size()));
        *value = *length ? text.data() : nullptr; return S_OK;
    }
    DWRITE_READING_DIRECTION STDMETHODCALLTYPE GetParagraphReadingDirection() override { return DWRITE_READING_DIRECTION_LEFT_TO_RIGHT; }
    HRESULT STDMETHODCALLTYPE GetLocaleName(UINT32, UINT32* length, const WCHAR** locale) override {
        *length = static_cast<UINT32>(text.size()); *locale = L"en-us"; return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetNumberSubstitution(UINT32, UINT32* length, IDWriteNumberSubstitution** value) override {
        *length = static_cast<UINT32>(text.size()); *value = nullptr; return S_OK;
    }
};
}

int TestGameFontFallbacks() {
    auto& fonts = cmm::FontLoader::Instance();
    fonts.Shutdown();
    const std::filesystem::path root(L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Crimson Desert");
    std::error_code error;
    const bool hasGame = std::filesystem::exists(root / L"0012" / L"0.pamt", error);
    const auto start = GetTickCount64();
    fonts.Initialize(nullptr, nullptr, hasGame ? root : std::filesystem::path{});
    FONT_EXPECT(GetTickCount64() - start < 250);
    const auto pendingFamily = fonts.ResolveFontFamilyForLanguage("eng");
    FONT_EXPECT(pendingFamily.empty() || fonts.IsReady());
    FONT_EXPECT(AwaitFonts());
    if (hasGame) {
        fonts.ResolveFontFamilyForLanguage("eng");
        const auto collection = fonts.GetFontCollection();
        const auto fallback = fonts.GetFontFallback();
        FONT_EXPECT(collection && fallback && fonts.GetLoadedGameFontCount() >= cmm::I18nManager::GetSupportedLanguages().size() - 1);
        for (const auto& language : cmm::I18nManager::GetSupportedLanguages()) {
            if (std::string_view(language.code) == "Auto") continue;
            const auto family = fonts.ResolveFontFamilyForLanguage(language.code);
            const auto languageFallback = fonts.GetFontFallback();
            FONT_EXPECT(!family.empty() && languageFallback);
            FONT_EXPECT(fonts.GetFontCollection() == collection);
            // 每种主语言都要能用游戏字体显示其他语言的代表字符。
            // Every primary language must render representative characters of the other languages with game fonts.
            for (const auto* sample : {L"中", L"繁", L"A", L"한", L"あ", L"Ä", L"œ", L"ñ", L"ã", L"Ж", L"è", L"ł", L"ğ", L"ع"}) {
                TextSource source(sample);
                UINT32 mapped = 0;
                float scale = 0;
                Microsoft::WRL::ComPtr<IDWriteFont> font;
                FONT_EXPECT(SUCCEEDED(languageFallback->MapCharacters(&source, 0, 1, collection.Get(), family.c_str(),
                    DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                    &mapped, &font, &scale)) && mapped == 1 && font);
                BOOL covered = FALSE;
                FONT_EXPECT(SUCCEEDED(font->HasCharacter(sample[0], &covered)) && covered);
                Microsoft::WRL::ComPtr<IDWriteFontFamily> mappedFamily;
                Microsoft::WRL::ComPtr<IDWriteLocalizedStrings> names;
                FONT_EXPECT(SUCCEEDED(font->GetFontFamily(&mappedFamily)) && SUCCEEDED(mappedFamily->GetFamilyNames(&names)));
                WCHAR name[256]{};
                FONT_EXPECT(SUCCEEDED(names->GetString(0, name, 256)));
                UINT32 index = 0; BOOL gameFont = FALSE;
                FONT_EXPECT(SUCCEEDED(collection->FindFamilyName(name, &index, &gameFont)) && gameFont);
                if (std::string_view(language.code) == "eng")
                    std::printf("[FONT] U+%04X -> %ls\n", static_cast<unsigned>(sample[0]), name);
            }
        }
        fonts.ResolveFontFamilyForLanguage("eng");
        fonts.Shutdown();
        // 已交给调用方的集合和回退对象在关闭后仍能创建字体面。
        // Collections and fallback objects already handed to callers can still create faces after shutdown.
        Microsoft::WRL::ComPtr<IDWriteFontFamily> heldFamily;
        Microsoft::WRL::ComPtr<IDWriteFont> heldFont;
        Microsoft::WRL::ComPtr<IDWriteFontFace> face;
        FONT_EXPECT(SUCCEEDED(collection->GetFontFamily(0, &heldFamily)) && SUCCEEDED(heldFamily->GetFont(0, &heldFont)) &&
            SUCCEEDED(heldFont->CreateFontFace(&face)));
    }
    fonts.Shutdown();
    fonts.Initialize(nullptr, nullptr, root / L"cmm-nonexistent-test-root");
    fonts.Shutdown();
    fonts.Initialize(nullptr);
    FONT_EXPECT(AwaitFonts());
    FONT_EXPECT(!fonts.GetFontCollection());
    FONT_EXPECT(fonts.ResolveFontFamilyForLanguage("eng") == L"Segoe UI");
    std::printf("[PASS] TestGameFontFallbacks%s\n", hasGame ? " (real game archives)" : " (archives unavailable)");
    return 0;
}
