#include "cmm_game_session.h"
#include "cmm_log.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <span>

namespace cmm {
namespace {
std::atomic<GameSessionState> state{GameSessionState::Unknown};
std::uintptr_t servicesSlot = 0;
struct ByteMatch { std::size_t offset; std::uint8_t value; };
// 本地研究已确认的角色服务指令契约，已对安装版本 1.0.0.3850 核对唯一匹配；不固定 RVA。
// Local research established these actor-service instruction contracts, uniquely checked against installed 1.0.0.3850; no RVA is fixed.
constexpr ByteMatch globalPattern[] = {
    {0,0x48},{1,0x8b},{2,0x05},{7,0x48},{8,0x8b},{9,0x48},{10,0x30},
    {11,0x4c},{12,0x8d},{13,0x45},{14,0xe0},{15,0x48},{16,0x8d},{17,0x54},
    {18,0x24},{19,0x28},{20,0x48},{21,0x8b},{22,0x89},{23,0xf0},{24,0},{25,0},{26,0},{27,0xe8},{32,0x90}
};
constexpr ByteMatch accessorPattern[] = {
    {0,0x48},{1,0x89},{2,0x5c},{3,0x24},{4,0x18},{5,0x48},{6,0x89},{7,0x54},
    {8,0x24},{9,0x10},{10,0x55},{11,0x56},{12,0x57},{13,0x41},{14,0x56},{15,0x41},
    {16,0x57},{17,0x48},{18,0x83},{19,0xec},{20,0x50},
    {0x23,0x48},{0x24,0x8b},{0x25,0x79},{0x26,0x58},
    {0xeb,0x49},{0xec,0x8b},{0xed,0x46},{0xee,0x58},
    {0xef,0x4c},{0xf0,0x8b},{0xf1,0xb0},{0xf2,0xd8},{0xf3,0},{0xf4,0},{0xf5,0}
};
bool ReadPointer(std::uintptr_t address, std::uintptr_t& value) {
    SIZE_T copied = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value, sizeof(value), &copied) && copied == sizeof(value);
}
std::size_t FindLoadedSlot(const std::uint8_t* image, std::size_t size) noexcept {
    // 游戏或加载器可保护映像页；读取失败时关闭自动检测，不让异常越过后台线程。
    // The game or loader may protect image pages; disable detection on read failures instead of unwinding the worker.
    __try { return FindGameSessionSlot(image, size); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
}

std::size_t FindGameSessionSlot(const std::uint8_t* image, std::size_t size) {
    const auto copy = [&](std::size_t offset, auto& value) {
        if (!image || offset > size || sizeof(value) > size - offset) return false;
        std::memcpy(&value, image + offset, sizeof(value));
        return true;
    };
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!copy(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < sizeof(dos) ||
        !copy(static_cast<std::size_t>(dos.e_lfanew), nt) || nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64 || nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC ||
        nt.OptionalHeader.SizeOfImage != size || nt.FileHeader.SizeOfOptionalHeader != sizeof(IMAGE_OPTIONAL_HEADER64) ||
        nt.FileHeader.NumberOfSections == 0 || nt.FileHeader.NumberOfSections > 96) return 0;
    const std::size_t table = dos.e_lfanew + sizeof(DWORD) + sizeof(IMAGE_FILE_HEADER) + nt.FileHeader.SizeOfOptionalHeader;
    const auto sectionAt = [&](unsigned index, IMAGE_SECTION_HEADER& section) {
        return copy(table + index * sizeof(section), section) && section.VirtualAddress <= size &&
            section.Misc.VirtualSize <= size - section.VirtualAddress;
    };
    const auto unique = [&](std::span<const ByteMatch> pattern) {
        std::size_t found = 0;
        const auto required = pattern.back().offset + 1;
        for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
            IMAGE_SECTION_HEADER section{};
            if (!sectionAt(i, section)) return std::size_t{0};
            if (!(section.Characteristics & IMAGE_SCN_MEM_EXECUTE) || section.Misc.VirtualSize < required) continue;
            const auto end = std::size_t(section.VirtualAddress) + section.Misc.VirtualSize - required + 1;
            for (std::size_t pos = section.VirtualAddress; pos < end; ++pos) {
                if (image[pos] != pattern[0].value || image[pos+1] != pattern[1].value || image[pos+2] != pattern[2].value) continue;
                if (std::all_of(pattern.begin(), pattern.end(), [&](auto item) { return image[pos+item.offset] == item.value; })) {
                    if (found) return std::size_t{0};
                    found = pos;
                }
            }
        }
        return found;
    };
    const auto global = unique(globalPattern);
    if (!global || !unique(accessorPattern)) return 0;
    std::int32_t displacement = 0;
    if (!copy(global + 3, displacement)) return 0;
    const auto target = static_cast<std::int64_t>(global) + 7 + displacement;
    if (target <= 0 || target % alignof(void*) || static_cast<std::uint64_t>(target) > size - sizeof(void*)) return 0;
    for (unsigned i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER section{};
        if (!sectionAt(i, section)) return 0;
        if ((section.Characteristics & IMAGE_SCN_MEM_WRITE) && !(section.Characteristics & IMAGE_SCN_MEM_EXECUTE) &&
            target >= section.VirtualAddress && target + sizeof(void*) <= std::uint64_t(section.VirtualAddress) + section.Misc.VirtualSize)
            return static_cast<std::size_t>(target);
    }
    return 0;
}

GameSessionState ReadGameSession(std::uintptr_t slot, GameSessionReadPointer read) {
    if (!slot || !read) return GameSessionState::Unknown;
    // 服务 → 管理器 → 活跃用户 → 本地角色；只读取签名校验过的三个字段，不调用游戏函数。
    // Services → manager → active user → local actor; read only the three signature-validated fields and call no game functions.
    constexpr std::size_t offsets[] = {0, 0x30, 0x58, 0xd8};
    std::uintptr_t addresses[4]{}, values[4]{};
    auto pointer = slot;
    for (unsigned i = 0; i < 4; ++i) {
        if (pointer > std::numeric_limits<std::uintptr_t>::max() - offsets[i]) return GameSessionState::Unknown;
        addresses[i] = pointer + offsets[i];
        if (!read(addresses[i], values[i])) return GameSessionState::Unknown;
        if (!values[i]) return GameSessionState::Frontend;
        pointer = values[i];
    }
    std::uintptr_t header = 0;
    if (!read(pointer, header) || !header) return GameSessionState::Unknown;
    // 读完后核对链身份，加载和退出期间的竞态不发布为游玩状态。
    // Recheck chain identity after reading so loading and exit races are never published as playing.
    for (unsigned i = 0; i < 4; ++i) {
        std::uintptr_t current = 0;
        if (!read(addresses[i], current) || current != values[i]) return GameSessionState::Unknown;
    }
    return GameSessionState::Playing;
}

void InitializeGameSession() {
    servicesSlot = 0;
    state.store(GameSessionState::Unknown, std::memory_order_release);
    const auto* image = reinterpret_cast<const std::uint8_t*>(GetModuleHandleW(nullptr));
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    SIZE_T copied = 0;
    if (!image || !ReadProcessMemory(GetCurrentProcess(), image, &dos, sizeof(dos), &copied) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < sizeof(dos) || dos.e_lfanew > 1048576 ||
        !ReadProcessMemory(GetCurrentProcess(), image + dos.e_lfanew, &nt, sizeof(nt), &copied)) return;
    // 映像只扫描一次；无法识别的游戏更新保留未知状态，玩家仍能手动选择背景。
    // Scan the image once; unrecognized game updates stay unknown and players can still select a background manually.
    const auto slot = FindLoadedSlot(image, nt.OptionalHeader.SizeOfImage);
    if (slot) servicesSlot = reinterpret_cast<std::uintptr_t>(image) + slot;
    LogInfo("Game session detection: %s", slot ? "local actor contract verified" : "unavailable for this image");
    PollGameSession();
}
void PollGameSession() { state.store(ReadGameSession(servicesSlot, ReadPointer), std::memory_order_release); }
GameSessionState GetGameSessionState() noexcept { return state.load(std::memory_order_acquire); }
}
