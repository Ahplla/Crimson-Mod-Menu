#pragma once

#include "core/cmm_memory_scanner.h"
#include <cstring>

namespace cmm::hook::native_ui {

struct UiBindings {
    std::uintptr_t base{}, renderer{}, playback{}, record{}, gpuDraw{};
    std::size_t size{};
    unsigned commands{};
    explicit operator bool() const noexcept {
        return renderer && playback && record && gpuDraw && commands;
    }
};

// 从绘制调用反查所属函数，再核对同一函数内的性能标记。相对位移随游戏更新变化。
// Locate the draw's enclosing function and verify its profiling marker. Relative displacements vary by build.
inline bool HasUiMarker(scanner::CodeRange function) noexcept {
    constexpr char marker[] = "UIRenderer2_renderInstances";
    for (auto p = function.begin; function.end - p >= 7; ++p) {
        if (p[0] != 0x48 || p[1] != 0x8D || p[2] != 0x15) continue;
        const auto target = scanner::ResolveRipRelative(p, 3, 7);
        if (target && scanner::IsReadableMemory(target, sizeof(marker)) &&
            !std::memcmp(target, marker, sizeof(marker))) return true;
    }
    return false;
}

inline UiBindings DiscoverUi(const scanner::ImageView& image) noexcept {
    UiBindings result{};
    if (!image) return result;
    result.base = reinterpret_cast<std::uintptr_t>(image.base);
    result.size = image.size;
    const auto locate = [&](const char* pattern) {
        const auto hit = scanner::FindUniqueCodePattern(image, pattern);
        return hit ? scanner::FindContainingFunction(image, hit) : scanner::CodeRange{};
    };
    const auto renderer = locate("BA 06 00 00 00 FF 90 28 03 00 00");
    if (!renderer || !HasUiMarker(renderer)) return result;
    result.renderer = reinterpret_cast<std::uintptr_t>(renderer.begin);

    // 直接参数与间接参数的回放共用绘制槽。第五个参数必须从原始参数块读取。
    // Direct and indirect replay share a draw slot. The fifth field must come from the original packet.
    const auto replay = locate("45 8B 43 04 41 8B 13 4C 8B 90 28 03 00 00 41 8B 41 10");
    result.playback = reinterpret_cast<std::uintptr_t>(replay.begin);
    const auto recorder = locate("41 BF 77 00 00 00 74 ?? 41 8B CF E8");
    result.record = reinterpret_cast<std::uintptr_t>(recorder.begin);

    // 从 DrawIndexedInstanced 调用前的成员读取中提取命令列表包装对象偏移。
    // Extract the command list wrapper offset from the member load before DrawIndexedInstanced.
    const auto member = scanner::FindUniqueCodePattern(image,
        "49 8B 86 ?? ?? ?? ?? 44 8B CB 44 8B C7 8B D6 48 8B 48 08 48 8B 01 4C 8B 50 68");
    if (member) {
        const auto draw = scanner::FindContainingFunction(image, member);
        if (draw && draw.end - member >= 26) {
            std::memcpy(&result.commands, member + 3, sizeof(result.commands));
            if (result.commands && result.commands < 0x10000 && result.commands % sizeof(void*) == 0)
                result.gpuDraw = reinterpret_cast<std::uintptr_t>(draw.begin);
        }
    }
    return result;
}

}
