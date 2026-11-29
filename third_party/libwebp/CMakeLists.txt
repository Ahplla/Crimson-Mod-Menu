# 文件用途：仓库内嵌的 libwebp 解码器静态库（仅解码，供 WIC 无法识别的 WebP 素材使用）。
# File purpose: vendored libwebp decoder static library (decode only, for WebP assets WIC cannot read).
#
# 上游版本：libwebp 1.6.0（git d7bc35d2a5df1e5dac63c07936acce0f8b20079b）。
# Upstream: libwebp 1.6.0 (git d7bc35d2a5df1e5dac63c07936acce0f8b20079b).
#
# 只保留 webpdecoder 目标实际编译的单元：src/dec、src/dsp 的解码部分与 src/utils 的公共部分。
# Only the units the upstream webpdecoder target compiles are kept: src/dec, the decoder part of src/dsp and the common part of src/utils.
#
# src/webp/config.h 由上游 CMake 在本机（MSVC x64 / Windows）生成后入库，条件与源树一致。
# src/webp/config.h is the header upstream CMake generated on this machine (MSVC x64 / Windows) and is committed as-is.

set(CMM_LIBWEBP_SOURCES
    src/dec/alpha_dec.c
    src/dec/buffer_dec.c
    src/dec/frame_dec.c
    src/dec/idec_dec.c
    src/dec/io_dec.c
    src/dec/quant_dec.c
    src/dec/tree_dec.c
    src/dec/vp8_dec.c
    src/dec/vp8l_dec.c
    src/dec/webp_dec.c
    src/dsp/alpha_processing.c
    src/dsp/alpha_processing_mips_dsp_r2.c
    src/dsp/alpha_processing_neon.c
    src/dsp/alpha_processing_sse2.c
    src/dsp/alpha_processing_sse41.c
    src/dsp/cpu.c
    src/dsp/dec.c
    src/dsp/dec_clip_tables.c
    src/dsp/dec_mips32.c
    src/dsp/dec_mips_dsp_r2.c
    src/dsp/dec_msa.c
    src/dsp/dec_neon.c
    src/dsp/dec_sse2.c
    src/dsp/dec_sse41.c
    src/dsp/filters.c
    src/dsp/filters_mips_dsp_r2.c
    src/dsp/filters_msa.c
    src/dsp/filters_neon.c
    src/dsp/filters_sse2.c
    src/dsp/lossless.c
    src/dsp/lossless_avx2.c
    src/dsp/lossless_mips_dsp_r2.c
    src/dsp/lossless_msa.c
    src/dsp/lossless_neon.c
    src/dsp/lossless_sse2.c
    src/dsp/lossless_sse41.c
    src/dsp/rescaler.c
    src/dsp/rescaler_mips32.c
    src/dsp/rescaler_mips_dsp_r2.c
    src/dsp/rescaler_msa.c
    src/dsp/rescaler_neon.c
    src/dsp/rescaler_sse2.c
    src/dsp/upsampling.c
    src/dsp/upsampling_mips_dsp_r2.c
    src/dsp/upsampling_msa.c
    src/dsp/upsampling_neon.c
    src/dsp/upsampling_sse2.c
    src/dsp/upsampling_sse41.c
    src/dsp/yuv.c
    src/dsp/yuv_mips32.c
    src/dsp/yuv_mips_dsp_r2.c
    src/dsp/yuv_neon.c
    src/dsp/yuv_sse2.c
    src/dsp/yuv_sse41.c
    src/utils/bit_reader_utils.c
    src/utils/color_cache_utils.c
    src/utils/filters_utils.c
    src/utils/huffman_utils.c
    src/utils/palette.c
    src/utils/quant_levels_dec_utils.c
    src/utils/random_utils.c
    src/utils/rescaler_utils.c
    src/utils/thread_utils.c
    src/utils/utils.c
)

add_library(cmm_libwebpdecoder STATIC ${CMM_LIBWEBP_SOURCES})

# 上游以 HAVE_CONFIG_H 引入 src/webp/config.h；头文件按 "src/..." 形式引用，因此包含根目录即可。
# Upstream pulls in src/webp/config.h through HAVE_CONFIG_H; headers are included as "src/...", so the tree root is enough.
target_compile_definitions(cmm_libwebpdecoder PRIVATE HAVE_CONFIG_H)
target_include_directories(cmm_libwebpdecoder PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")

# MSVC 默认按扩展名把 .c 当 C 编译；上游按 C99 编写，关闭与 C 无关的 C++ 运行时检查项。
# MSVC compiles .c as C by extension; upstream is C99, so drop the C++ runtime-check item.
if(MSVC)
    target_compile_options(cmm_libwebpdecoder PRIVATE /W0)
endif()
