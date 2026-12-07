// 验证只读游戏状态检测对加载、退出、失效指针与换代竞态的处理。
// Verify read-only session detection across loading, exit, invalid pointers and replacement races.
#include "core/cmm_game_session.h"
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#define SESSION_CHECK(x) do { if (!(x)) { std::printf("[FAIL] GameSession:%d: %s\n", __LINE__, #x); return 1; } } while (false)
namespace {
std::map<std::uintptr_t, std::uintptr_t> memory;
std::map<std::uintptr_t, std::uint8_t> rawBytes;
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
bool ReadBytesMock(std::uintptr_t address, void* out, std::size_t bytes) {
    auto* dst = static_cast<std::uint8_t*>(out);
    for (std::size_t i = 0; i < bytes; ++i) {
        const auto it = rawBytes.find(address + i);
        if (it != rawBytes.end()) {
            dst[i] = it->second;
            continue;
        }
        const std::uintptr_t aligned = (address + i) & ~std::uintptr_t(sizeof(std::uintptr_t) - 1);
        const auto wordIt = memory.find(aligned);
        if (wordIt == memory.end()) return false;
        const std::size_t shift = ((address + i) - aligned) * 8u;
        dst[i] = static_cast<std::uint8_t>((wordIt->second >> shift) & 0xffu);
    }
    return true;
}
void WriteStringMock(std::uintptr_t address, const char* text) {
    for (std::size_t i = 0; ; ++i) {
        rawBytes[address + i] = static_cast<std::uint8_t>(text[i]);
        if (text[i] == '\0') break;
    }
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

    // 验证原生 UIManager 菜单容器读取（仅在菜单视图可见时判定为打开；HUD 视图不影响判定）。
    // Verify native UIManager menu container reading (only presented menu views count as open; HUD views do not).
    {
        memory.clear();
        rawBytes.clear();
        GameMenuContract mc{0x1000, 0x78, 0x30eb8, 0x30ec0};
        memory[0x1000] = 0x2000;
        memory[0x2078] = 0x3000;
        memory[0x3010] = 0x4000;
        memory[0x4000 + 0x30eb8] = 0x5000;
        memory[0x4000 + 0x30ec0] = 3;
        memory[0x5000] = 0x6000; // HudView
        memory[0x5008] = 0x7000; // WorldMapView
        memory[0x5010] = 0x8000; // MainMenuView2

        auto setupView = [](std::uintptr_t view, std::uintptr_t base, const char* name, std::uint8_t flags, std::uint8_t parentFlags) {
            memory[view + 0xa0] = base;
            memory[base + 0x08] = 0;
            memory[base + 0x28] = base + 0x100;
            memory[view + 0x108] = base + 0x200;
            WriteStringMock(base + 0x200, name);
            const std::uintptr_t container = base + 0x300;
            memory[base + 0x100 + 0x120] = container;
            memory[container + 0xa0] = 0;
            memory[container + 0x48] = 1;
            memory[container + 0x40] = base + 0x400;
            const std::uintptr_t rootNode = base + 0x500;
            const std::uintptr_t parentNode = base + 0x700;
            memory[base + 0x400] = rootNode;
            memory[rootNode + 0xa0] = 0;
            memory[rootNode + 0x38] = parentNode;
            memory[parentNode + 0x38] = 0;
            rawBytes[rootNode + 0xb8] = flags;
            rawBytes[parentNode + 0xb8] = parentFlags;
        };

        setupView(0x6000, 0x10000, "HudView", 0x40, 0x40);
        setupView(0x7000, 0x20000, "WorldMapView", 0x60, 0x40);
        setupView(0x8000, 0x30000, "MainMenuView2", 0x60, 0x40);
        SESSION_CHECK(ReadGameMenuState(mc, 0, ReadBytesMock) == GameMenuState::Closed);

        rawBytes[0x10500 + 0xb8] = 0x60; // HudView hidden -> still Closed because no menu is open
        SESSION_CHECK(ReadGameMenuState(mc, 0, ReadBytesMock) == GameMenuState::Closed);

        rawBytes[0x20500 + 0xb8] = 0x40; // WorldMapView presented -> Open
        SESSION_CHECK(ReadGameMenuState(mc, 0, ReadBytesMock) == GameMenuState::Open);

        rawBytes[0x20500 + 0xb8] = 0x60;
        rawBytes[0x30500 + 0xb8] = 0x40; // MainMenuView2 presented -> Open
        SESSION_CHECK(ReadGameMenuState(mc, 0, ReadBytesMock) == GameMenuState::Open);

        rawBytes[0x30700 + 0xb8] = 0x00; // MainMenuView2 parent missing 0x40 -> Closed
        SESSION_CHECK(ReadGameMenuState(mc, 0, ReadBytesMock) == GameMenuState::Closed);

        SESSION_CHECK(ReadGameMenuState(GameMenuContract{}, 0, ReadBytesMock) == GameMenuState::Unknown);
        SESSION_CHECK(ReadGameMenuState(mc, 0, nullptr) == GameMenuState::Unknown);
    }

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
        GameMenuContract menuContract{};
        const bool menuOk = FindGameMenuContract(image, nt->OptionalHeader.SizeOfImage, menuContract);
        UnmapViewOfFile(image); CloseHandle(mapping); CloseHandle(file);
        SESSION_CHECK(ok && contract.slot);
        SESSION_CHECK(menuOk && menuContract.uiRootRegistrySlot);
        std::printf("[PASS] Installed game session contract verified: slot=0x%zx offsets=0x%zx/0x%zx/0x%zx\n",
                    contract.slot, contract.managerOffset, contract.activeUserOffset, contract.actorOffset);
        std::printf("[PASS] Installed game menu contract verified: slot=0x%zx array=0x%zx views=0x%zx/0x%zx\n",
                    menuContract.uiRootRegistrySlot, menuContract.uiManagerArrayOffset,
                    menuContract.viewsOffset, menuContract.viewCountOffset);
    }
    std::printf("[PASS] TestGameSession\n");
    return 0;
}
