#pragma once

#include <cstddef>
#include <cstdint>

namespace cmm {
enum class GameSessionState { Unknown, Frontend, Playing };
enum class GameMenuState { Unknown, Closed, Open };

// 只读检测当前本地角色与原生 UI 菜单容器，初始化扫描在后台执行，渲染线程只读取原子快照。
// Detect the current local actor and native UI menu container read-only; initialize on the worker and expose only atomic snapshots to rendering.
void InitializeGameSession();
void PollGameSession();
GameSessionState GetGameSessionState() noexcept;
GameMenuState GetGameMenuState() noexcept;

struct GameSessionContract {
    std::size_t slot = 0;
    std::size_t managerOffset = 0;
    std::size_t activeUserOffset = 0;
    std::size_t actorOffset = 0;
};

struct GameMenuContract {
    std::size_t uiRootRegistrySlot = 0;
    std::size_t uiManagerArrayOffset = 0;
    std::size_t viewsOffset = 0;
    std::size_t viewCountOffset = 0;
};

// 输入为内存布局的 PE 映像；签名歧义、布局变更或越界都返回零/false。
// Input is a PE image in memory layout; ambiguous signatures, changed layouts and out-of-range data fail closed.
bool FindGameSessionContract(const std::uint8_t* image, std::size_t size, GameSessionContract& out);
bool FindGameMenuContract(const std::uint8_t* image, std::size_t size, GameMenuContract& out);
std::size_t FindGameSessionSlot(const std::uint8_t* image, std::size_t size);
using GameSessionReadPointer = bool (*)(std::uintptr_t address, std::uintptr_t& value);
using GameMemoryReadBytes = bool (*)(std::uintptr_t address, void* out, std::size_t bytes);
GameSessionState ReadGameSession(std::uintptr_t slot, GameSessionReadPointer read);
GameSessionState ReadGameSession(const GameSessionContract& contract, std::uintptr_t baseAddress, GameSessionReadPointer read);
GameMenuState ReadGameMenuState(const GameMenuContract& contract, std::uintptr_t baseAddress, GameMemoryReadBytes read);
}
