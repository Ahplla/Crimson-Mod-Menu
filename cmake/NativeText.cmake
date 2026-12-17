# 为独立文字后端锁定静态依赖，禁用系统文字后端。
# Pin static dependencies for native text and disable platform text backends.
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()
include(FetchContent)
function(cmm_add_native_text)
    set(BUILD_SHARED_LIBS OFF)
    set(BUILD_TESTING OFF)
    set(FT_DISABLE_BZIP2 ON)
    set(FT_DISABLE_BROTLI ON)
    set(FT_DISABLE_PNG ON)
    set(FT_DISABLE_ZLIB ON)
    set(FT_DISABLE_HARFBUZZ ON)
    set(HB_BUILD_SUBSET OFF)
    set(HB_HAVE_DIRECTWRITE OFF)
    set(HB_HAVE_GDI OFF)
    set(HB_HAVE_UNISCRIBE OFF)
    FetchContent_Declare(cmm_freetype
        URL https://codeload.github.com/freetype/freetype/tar.gz/refs/tags/VER-2-14-3
        URL_HASH SHA256=dc49de6b01a266eef4876a4dd34d9842c475d3e28ff2eff63bd2fb760ab56261)
    FetchContent_Declare(cmm_harfbuzz
        URL https://codeload.github.com/harfbuzz/harfbuzz/tar.gz/refs/tags/12.3.2
        URL_HASH SHA256=3ca6621821e19266710ec1a0cb6146fdc832a75828f7c55fea5502c2a810c3c8)
    FetchContent_Declare(cmm_sheenbidi
        URL https://codeload.github.com/Tehreer/SheenBidi/tar.gz/refs/tags/v2.9.0
        URL_HASH SHA256=e90ae142c6fc8b94366f3526f84b349a2c10137f87093db402fe51f6eace6d13)
    FetchContent_MakeAvailable(cmm_freetype cmm_harfbuzz cmm_sheenbidi)
    add_library(cmm_native_text STATIC
        src/rendering/cmm_native_text.cpp
        src/rendering/cmm_text_layout.cpp)
    target_include_directories(cmm_native_text PUBLIC src)
    target_link_libraries(cmm_native_text PRIVATE freetype harfbuzz SheenBidi::SheenBidi)
endfunction()
cmm_add_native_text()
