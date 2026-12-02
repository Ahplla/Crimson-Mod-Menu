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

// 输入为内存布局的 PE 映像；签名歧义、布局变更或越界都返回零。
// Input is a PE image in memory layout; ambiguous signatures, changed layouts and out-of-range data return zero.
std::size_t FindGameSessionSlot(const std::uint8_t* image, std::size_t size);
using GameSessionReadPointer = bool (*)(std::uintptr_t address, std::uintptr_t& value);
GameSessionState ReadGameSession(std::uintptr_t slot, GameSessionReadPointer read);
}
