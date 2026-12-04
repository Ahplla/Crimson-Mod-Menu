// 仅声明 stb_vorbis 公共接口，避免在多个编译单元重复生成实现。
// Declare stb_vorbis public API only so the implementation is not duplicated across translation units.
#pragma once
#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"
#undef STB_VORBIS_HEADER_ONLY
