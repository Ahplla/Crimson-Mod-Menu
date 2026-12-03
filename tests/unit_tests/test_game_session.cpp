// 验证只读游戏状态检测对加载、退出、失效指针与换代竞态的处理。
// Verify read-only session detection across loading, exit, invalid pointers and replacement races.
#include "core/cmm_game_session.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <vector>

#define SESSION_CHECK(x) do { if (!(x)) { std::printf("[FAIL] GameSession:%d: %s\n", __LINE__, #x); return 1; } } while (false)
namespace {
std::map<std::uintptr_t, std::uintptr_t> memory;
unsigned reads = 0;
bool race = false;
bool Read(std::uintptr_t address, std::uintptr_t& value) {
    ++reads;
    const auto found = memory.find(address);
    if (found == memory.end()) return false;
    value = found->second;
    if (race && reads == 6) value += 8;
    return true;
}
}
int TestGameSession() {
    using namespace cmm;
    memory = {{0x1000,0x2000},{0x2030,0x3000},{0x3058,0x4000},{0x40d8,0x5000},{0x5000,0x6000}};
    SESSION_CHECK(ReadGameSession(0x1000, Read) == GameSessionState::Playing);
    for (const auto address : {0x1000u,0x2030u,0x3058u,0x40d8u}) {
        const auto old = memory[address]; memory[address] = 0;
        SESSION_CHECK(ReadGameSession(0x1000, Read) == GameSessionState::Frontend);
        memory.erase(address);
        SESSION_CHECK(ReadGameSession(0x1000, Read) == GameSessionState::Unknown);
        memory[address] = old;
    }
    reads = 0; race = true;
    SESSION_CHECK(ReadGameSession(0x1000, Read) == GameSessionState::Unknown);
    race = false;
    SESSION_CHECK(ReadGameSession(0x1000, Read) == GameSessionState::Playing);
    SESSION_CHECK(ReadGameSession(0, Read) == GameSessionState::Unknown);
    SESSION_CHECK(ReadGameSession(0x1000, nullptr) == GameSessionState::Unknown);
    std::vector<std::uint8_t> malformed(4096);
    SESSION_CHECK(FindGameSessionSlot(nullptr, 0) == 0 && FindGameSessionSlot(malformed.data(), malformed.size()) == 0);

    // 可选的已安装游戏离线核对只映射文件，不启动游戏或调用游戏代码。
    // Optional installed-game verification maps the file without starting the game or executing game code.
    if (const auto* path = std::getenv("CMM_TEST_GAME_IMAGE")) {
        const auto file = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        SESSION_CHECK(file != INVALID_HANDLE_VALUE);
        const auto mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY | SEC_IMAGE_NO_EXECUTE, 0, 0, nullptr);
        SESSION_CHECK(mapping);
        const auto* image = static_cast<const std::uint8_t*>(MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0));
        SESSION_CHECK(image);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(image);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(image + dos->e_lfanew);
        GameSessionContract contract{};
        const bool ok = FindGameSessionContract(image, nt->OptionalHeader.SizeOfImage, contract);
        UnmapViewOfFile(image); CloseHandle(mapping); CloseHandle(file);
        SESSION_CHECK(ok && contract.slot);
        std::printf("[PASS] Installed game session contract verified: slot=0x%zx offsets=0x%zx/0x%zx/0x%zx\n",
                    contract.slot, contract.managerOffset, contract.activeUserOffset, contract.actorOffset);
    }
    std::printf("[PASS] TestGameSession\n");
    return 0;
}
