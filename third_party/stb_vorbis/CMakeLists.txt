# 文件用途：仓库内嵌的 stb_vorbis Ogg Vorbis 解码器静态库。
# File purpose: vendored stb_vorbis Ogg Vorbis decoder static library.
#
# 上游版本：stb_vorbis v1.25（nothings/stb）。
# Upstream: stb_vorbis v1.25 (nothings/stb).
add_library(cmm_stb_vorbis STATIC stb_vorbis.c)

target_compile_definitions(cmm_stb_vorbis PRIVATE
    STB_VORBIS_NO_STDIO
    STB_VORBIS_NO_PUSHDATA_API
)
target_include_directories(cmm_stb_vorbis PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# 关闭第三方纯 C 代码的 MSVC 警告，保持项目自身 /W3 整洁。
# Suppress MSVC warnings on third-party C code to keep the project's /W3 build clean.
if(MSVC)
    target_compile_options(cmm_stb_vorbis PRIVATE /W0)
endif()
