#pragma once

#include <cstddef>
#include <cstdint>

namespace cmm {
enum class GameSessionState { Unknown, Frontend, Playing };

// 只读检测当前本地角色，初始化扫描在后台执行，渲染线程只读取原子快照。
// Detect the current local actor read-only; initialize on the worker and expose only an atomic snapshot to rendering.
void InitializeGameSession();
void PollGameSession();
GameSessionState GetGameSessionState() noexcept;

struct GameSessionContract {
    std::size_t slot = 0;
    std::size_t managerOffset = 0;
    std::size_t activeUserOffset = 0;
    std::size_t actorOffset = 0;
};

// 输入为内存布局的 PE 映像；签名歧义、布局变更或越界都返回零/false。
// Input is a PE image in memory layout; ambiguous signatures, changed layouts and out-of-range data fail closed.
bool FindGameSessionContract(const std::uint8_t* image, std::size_t size, GameSessionContract& out);
std::size_t FindGameSessionSlot(const std::uint8_t* image, std::size_t size);
using GameSessionReadPointer = bool (*)(std::uintptr_t address, std::uintptr_t& value);
GameSessionState ReadGameSession(std::uintptr_t slot, GameSessionReadPointer read);
GameSessionState ReadGameSession(const GameSessionContract& contract, std::uintptr_t baseAddress, GameSessionReadPointer read);
}
