// 使用完整 Windows 头文件和真实宏，验证 SDK 在模组常见包含顺序下可用。
// Use full Windows headers and real macros to verify typical mod include orders.
#undef WIN32_LEAN_AND_MEAN
#undef NOMINMAX
#include <windows.h>
#include <mmsystem.h>
#include "crimson_mod_menu.hpp"
#include <clocale>
#include <limits>
#include <cstdio>

#if !defined(DrawText) || !defined(PlaySound) || !defined(min) || !defined(max)
#error SDK must preserve caller Windows macros
#endif

#define SDK_EXPECT(x) do { if (!(x)) { std::printf("[FAIL] SDK line %d: %s\n", __LINE__, #x); return 1; } } while (false)

int TestSdkCompatibility() {
    crimson::Client client;
    SDK_EXPECT(!client.PlayUiSound(CRIMSON_SOUND_DEFAULT));
    SDK_EXPECT(!client.PlaySound(CRIMSON_SOUND_DEFAULT));
    SDK_EXPECT(!client.DrawOverlayText(nullptr, "text", 0, 0, 1, 1));
    SDK_EXPECT(!client.DrawText(nullptr, L"text", 0, 0, 1, 1));
    // 验证高层声明式 crimson::App 在完整 Windows 宏环境下可正常构造与声明控件。
    // Verify declarative crimson::App constructs and declares controls cleanly under full Windows macros.
    crimson::App compat_app("compat_test_mod", "Compat Test Mod");
    bool compat_flag = true;
    compat_app.Tab("General", "General").Section("Main", "Main").Toggle("Enabled", "Enable", compat_flag);
    SDK_EXPECT(compat_app.GetBool("General", "Enabled") == true);
    const auto previousMode = _configthreadlocale(_ENABLE_PER_THREAD_LOCALE);
    const std::string previousLocale = std::setlocale(LC_NUMERIC, nullptr);
    struct Restore {
        int mode;
        std::string locale;
        ~Restore() { std::setlocale(LC_NUMERIC, locale.c_str()); _configthreadlocale(mode); }
    } restore{previousMode, previousLocale};
    SDK_EXPECT(std::setlocale(LC_NUMERIC, "German_Germany.1252") != nullptr);
    SDK_EXPECT(crimson::FormatRangeValue(1.25f, 2.5f) == "1.25,2.5");
    float low = 0, high = 0;
    SDK_EXPECT(crimson::ParseRangeValue(" +2.5 ~ 1.25 ", low, high) && low == 1.25f && high == 2.5f);
    for (const auto* invalid : {"nan,inf", "10abc,20xyz", "1,2,3", "1e50,2", "1,", ",2", "+-1,2"}) {
        low = 10; high = 20;
        SDK_EXPECT(!crimson::ParseRangeValue(invalid, low, high) && low == 10 && high == 20);
    }
    SDK_EXPECT(crimson::FormatRangeValue(std::numeric_limits<float>::quiet_NaN(), 1).empty());
    SDK_EXPECT(crimson::FormatRangeValue(2147483648.0f, 1, true).empty());
    SDK_EXPECT(crimson::FormatRangeValue(-2147483648.0f, 1, true) == "-2147483648,1");
    SDK_EXPECT(crimson::FormatRangeValue(1.5f, -1.5f, true) == "2,-2");
#ifdef UNICODE
    std::printf("[PASS] TestSdkCompatibility (Unicode)\n");
#else
    std::printf("[PASS] TestSdkCompatibility (ANSI)\n");
#endif
    return 0;
}
