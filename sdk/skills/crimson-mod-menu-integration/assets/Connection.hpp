#pragma once

#include <crimson_mod_menu.hpp>

#include <cstddef>
#include <cstdint>

namespace cmm::integration {

enum class ConnectResult { HostAbsent, ApiUnavailable, Ready };

// Connects to the host module and validates the negotiated CrimsonModMenuApiV1
// prefix automatically from the target SDK's struct layout without hardcoding
// member names. The caller serializes the session and keeps the host module
// loaded throughout negotiation, API calls, and cleanup.
inline ConnectResult Connect(HMODULE host, CrimsonModMenuApiV1& api) {
    api = {};
    if (!host) return ConnectResult::HostAbsent;

    CrimsonModMenuApiV1 candidate{};
    if (!crimson::v1::LoadApi(candidate, host)) return ConnectResult::ApiUnavailable;

    // Every member from set_tab_actions through the end of candidate.struct_size
    // in CrimsonModMenuApiV1 is a function pointer. Validate all advertised slots
    // automatically so appending new fields to the SDK never requires editing
    // hardcoded member lists here.
    static_assert((sizeof(CrimsonModMenuApiV1) - CRIMSON_MOD_MENU_API_V1_BASE_SIZE) % sizeof(void*) == 0,
                  "CrimsonModMenuApiV1 tail must consist of pointer-sized function slots");
    if (candidate.struct_size < CRIMSON_MOD_MENU_API_V1_BASE_SIZE ||
        candidate.struct_size > sizeof(CrimsonModMenuApiV1) ||
        (candidate.struct_size - CRIMSON_MOD_MENU_API_V1_BASE_SIZE) % sizeof(void*) != 0) {
        return ConnectResult::ApiUnavailable;
    }

    const auto* raw = reinterpret_cast<const unsigned char*>(&candidate);
    for (std::size_t off = CRIMSON_MOD_MENU_API_V1_BASE_SIZE; off < candidate.struct_size; off += sizeof(void*)) {
        std::uintptr_t ptr = 0;
        std::memcpy(&ptr, raw + off, sizeof(ptr));
        if (ptr == 0) return ConnectResult::ApiUnavailable;
    }

    api = candidate;
    return ConnectResult::Ready;
}

}  // namespace cmm::integration
