// 在独立 ANSI 编译单元重复 SDK 验证，确保与 Unicode 调用方共存并保留 Windows 宏。
// Repeat SDK checks in an ANSI translation unit to verify coexistence with Unicode callers and preservation of Windows macros.
#undef UNICODE
#undef _UNICODE
#define TestSdkCompatibility TestSdkCompatibilityAnsi
#include "test_sdk_compat.cpp"
