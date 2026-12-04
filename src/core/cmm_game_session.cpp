#include "cmm_game_session.h"
#include "cmm_log.h"
#include "cmm_memory_scanner.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <span>

namespace cmm {
namespace {
std::atomic<GameSessionState> state{GameSessionState::Unknown};
GameSessionContract activeContract{};
std::uintptr_t imageBase = 0;
// 跨版本指令模板（IDA 模式）：保留操作码与 ModRM 约束，放开对象链位移字节并在命中后反解验证，不固定 RVA 或偏移。
// Cross-version instruction templates (IDA pattern): fix opcodes and ModRM while wildcarding chain displacements and capturing/validating them from matched instructions.
constexpr const char* kGlobalPatternIda =
    "48 8B 05 ?? ?? ?? ?? 48 8B 48 ?? 4C 8D 45 E0 48 8D 54 24 28 48 8B 89 F0 00 00 00 E8 ?? ?? ?? ?? 90";
constexpr const char* kAccessorPrologueIda =
    "48 89 5C 24 18 48 89 54 24 10 55 56 57 41 56 41 57 48 83 EC 50";
bool ReadPointer(std::uintptr_t address, std::uintptr_t& value) {
    SIZE_T copied = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void*>(address), &value, sizeof(value), &copied) && copied == sizeof(value);
}
bool FindLoadedContract(const std::uint8_t* image, std::size_t size, GameSessionContract& out) noexcept {
    // 游戏或加载器可保护映像页；读取失败时关闭自动检测，不让异常越过后台线程。
    // The game or loader may protect image pages; disable detection on read failures instead of unwinding the worker.
    __try { return FindGameSessionContract(image, size, out); }
    __except (EXCEPTION_EXECUTE_HANDLER) { out = {}; return false; }
}
bool ValidOffset(std::size_t offset) noexcept {
    return offset >= sizeof(void*) && offset <= 0x1000u && (offset % alignof(void*)) == 0;
}
}

bool FindGameSessionContract(const std::uint8_t* image, std::size_t size, GameSessionContract& out) {
    out = {};
    const scanner::ImageView view = scanner::OpenMemoryImage(image, size);
    if (!view || view.size != size) return false;

    const auto copy = [&](const std::uint8_t* ptr, auto& value) {
        if (!ptr || ptr < view.base) return false;
        const auto offset = static_cast<std::size_t>(ptr - view.base);
        if (offset > view.size || sizeof(value) > view.size - offset) return false;
        std::memcpy(&value, ptr, sizeof(value));
        return true;
    };

    // 使用统一抽象扫描引擎定位唯一全局槽引用指令，并在存在 .pdata 时校验其位于合法函数内。
    // Locate the unique global-slot reference via the unified scanner and verify it lies inside a valid .pdata function when present.
    const std::uint8_t* const globalHit = scanner::FindUniqueCodePattern(view, kGlobalPatternIda);
    if (!globalHit) return false;
    const bool hasPdata = scanner::HasExceptionDirectory(view);
    if (hasPdata && !scanner::FindContainingFunction(view, globalHit)) return false;

    // 定位本地角色访问函数：在可执行节中验证序言 + 内部三条对象链读取指令唯一匹配，并校验 .pdata 函数入口边界。
    // Locate the local-actor accessor: require a unique match of prologue plus the three chain loads, and verify the .pdata function start.
    const std::uint8_t* accessorHit = nullptr;
    std::uint32_t accessorMatches = 0;
    const auto* sections = IMAGE_FIRST_SECTION(view.headers);
    for (std::uint16_t i = 0; i < view.headers->FileHeader.NumberOfSections && accessorMatches < 2; ++i) {
        const IMAGE_SECTION_HEADER& sec = sections[i];
        const std::size_t secSize = static_cast<std::size_t>(sec.Misc.VirtualSize);
        if ((sec.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0 || secSize < 0xf6u ||
            sec.VirtualAddress >= view.size || secSize > view.size - sec.VirtualAddress) {
            continue;
        }
        const std::uint8_t* const secBegin = view.base + sec.VirtualAddress;
        const std::uint8_t* const secEnd = secBegin + secSize;
        if (!scanner::IsReadableMemory(secBegin, secSize)) continue;

        CrimsonScanRequest req{};
        req.struct_size = sizeof(req);
        req.scope = CRIMSON_SCAN_SCOPE_ADDRESS_RANGE;
        req.range_start = const_cast<std::uint8_t*>(secBegin);
        req.range_end = const_cast<std::uint8_t*>(secEnd);
        req.pattern_ida = kAccessorPrologueIda;

        void* candidates[64]{};
        CrimsonScanResult res{};
        res.struct_size = sizeof(res);
        res.out_matches = candidates;
        res.max_matches = 64;
        if (!scanner::ScanPattern(&req, &res)) continue;
        for (std::uint32_t k = 0; k < res.returned_matches; ++k) {
            const auto* p = static_cast<const std::uint8_t*>(candidates[k]);
            if (p + 0xf6u > secEnd) continue;
            if (p[0x23] != 0x48 || p[0x24] != 0x8b || p[0x25] != 0x79 ||
                p[0xeb] != 0x49 || p[0xec] != 0x8b || p[0xed] != 0x46 ||
                p[0xef] != 0x4c || p[0xf0] != 0x8b || p[0xf1] != 0xb0) {
                continue;
            }
            if (hasPdata) {
                const scanner::CodeRange fn = scanner::FunctionRangeAt(view, p);
                if (!fn || p + 0xf6u > fn.end) continue;
            }
            accessorHit = p;
            ++accessorMatches;
            if (accessorMatches >= 2) break;
        }
    }
    if (accessorMatches != 1 || !accessorHit) return false;

    // 解析全局指针槽并校验其对齐且落在映像可写非可执行数据节中。
    // Resolve the global pointer slot and verify it is pointer-aligned inside a writable non-executable data section.
    const std::uint8_t* const targetPtr = scanner::ResolveRipRelative(globalHit, 3, 7);
    if (!targetPtr || targetPtr <= view.base) return false;
    const auto targetRva = static_cast<std::size_t>(targetPtr - view.base);
    if ((targetRva % alignof(void*)) != 0 || targetRva > view.size - sizeof(void*)) return false;
    if (!scanner::IsWritableImageDataRange(view, targetPtr, sizeof(void*))) return false;

    // 从命中指令反解对象链偏移（manager / activeUser / actor），并校验三者一致且对齐。
    // Capture the chain offsets (manager, activeUser, actor) directly from matched instructions and validate alignment and bounds.
    std::uint8_t managerDisp = 0, activeUserDisp1 = 0, activeUserDisp2 = 0;
    std::uint32_t actorDisp = 0;
    if (!copy(globalHit + 10, managerDisp) ||
        !copy(accessorHit + 0x26, activeUserDisp1) ||
        !copy(accessorHit + 0xee, activeUserDisp2) ||
        !copy(accessorHit + 0xf2, actorDisp)) return false;
    if (activeUserDisp1 != activeUserDisp2 ||
        !ValidOffset(managerDisp) || !ValidOffset(activeUserDisp1) || !ValidOffset(actorDisp)) return false;

    out.slot = targetRva;
    out.managerOffset = managerDisp;
    out.activeUserOffset = activeUserDisp1;
    out.actorOffset = actorDisp;
    return true;
}

std::size_t FindGameSessionSlot(const std::uint8_t* image, std::size_t size) {
    GameSessionContract contract{};
    return FindGameSessionContract(image, size, contract) ? contract.slot : 0;
}

GameSessionState ReadGameSession(const GameSessionContract& contract, std::uintptr_t baseAddress, GameSessionReadPointer read) {
    if (!contract.slot || contract.slot > std::numeric_limits<std::uintptr_t>::max() - baseAddress || !read ||
        !ValidOffset(contract.managerOffset) || !ValidOffset(contract.activeUserOffset) || !ValidOffset(contract.actorOffset))
        return GameSessionState::Unknown;
    // 服务 → 管理器 → 活跃用户 → 本地角色；只读取签名反解校验过的三个字段，不调用游戏函数。
    // Services → manager → active user → local actor; read only the three signature-captured fields and call no game functions.
    const std::size_t offsets[] = {0, contract.managerOffset, contract.activeUserOffset, contract.actorOffset};
    std::uintptr_t addresses[4]{}, values[4]{};
    auto pointer = baseAddress + contract.slot;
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

GameSessionState ReadGameSession(std::uintptr_t slot, GameSessionReadPointer read) {
    if (!slot) return GameSessionState::Unknown;
    return ReadGameSession(GameSessionContract{slot, 0x30u, 0x58u, 0xd8u}, 0u, read);
}

void InitializeGameSession() {
    activeContract = {};
    imageBase = 0;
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
    GameSessionContract contract{};
    if (FindLoadedContract(image, nt.OptionalHeader.SizeOfImage, contract)) {
        activeContract = contract;
        imageBase = reinterpret_cast<std::uintptr_t>(image);
        LogInfo("Game session detection: local actor contract verified (slot=0x%zx offsets=0x%zx/0x%zx/0x%zx)",
                contract.slot, contract.managerOffset, contract.activeUserOffset, contract.actorOffset);
    } else {
        LogInfo("Game session detection: unavailable for this image");
    }
    PollGameSession();
}
void PollGameSession() {
    state.store(imageBase ? ReadGameSession(activeContract, imageBase, ReadPointer) : GameSessionState::Unknown,
                std::memory_order_release);
}
GameSessionState GetGameSessionState() noexcept { return state.load(std::memory_order_acquire); }
}
