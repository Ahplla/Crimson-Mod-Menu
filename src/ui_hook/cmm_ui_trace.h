#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <d3d12.h>

namespace cmm::hook::ui_trace {

// 对齐 Intel xefg_swapchain_d3d12_resource_data_t 的公开字段。仅复制元数据，从不访问资源内容。
// Match the public Intel xefg_swapchain_d3d12_resource_data_t fields. Copy metadata only, never resource contents.
struct Resource {
    std::uint32_t type, validity, x, y, width, height;
    ID3D12Resource* resource;
    std::uint32_t state;
};
static_assert(offsetof(Resource, resource) == 24 && offsetof(Resource, state) == 32);

struct Event {
    DWORD thread;
    std::uintptr_t context, list, resource;
    std::uint32_t present, type, validity, x, y, width, height, state;
    int result;
    unsigned uiRelation = 0;
};

inline constexpr unsigned kPresentId = 0xffffffffu;
inline constexpr unsigned kMissingData = 0xfffffffeu;

inline Event Snapshot(void* context, ID3D12CommandList* list, unsigned id, const void* data) noexcept {
    Resource tag{};
    tag.type = kMissingData;
    if (data) std::memcpy(&tag, data, offsetof(Resource, state) + sizeof(tag.state));
    return {GetCurrentThreadId(), reinterpret_cast<std::uintptr_t>(context), reinterpret_cast<std::uintptr_t>(list),
            reinterpret_cast<std::uintptr_t>(tag.resource), id, tag.type, tag.validity, tag.x, tag.y,
            tag.width, tag.height, tag.state, 0};
}

// 每个槽位只写一次，异步读取不会阻塞游戏线程。序号表示 CPU 调用顺序，不能代替 GPU 时间线。
// Single-use slots let the worker read without blocking game threads. Sequence numbers describe CPU calls only.
class Trace {
public:
    static constexpr unsigned capacity = 384;
    unsigned Reserve() noexcept {
        if (count.load(std::memory_order_relaxed) >= capacity) return capacity;
        return count.fetch_add(1, std::memory_order_relaxed);
    }
    void Publish(unsigned index, Event event, int result) noexcept {
        if (index >= capacity) return;
        event.result = result;
        slots[index].event = event;
        slots[index].ready.store(true, std::memory_order_release);
    }
    template<class Sink>
    void Drain(Sink sink) {
        while (next < capacity && slots[next].ready.load(std::memory_order_acquire)) {
            auto event = slots[next].event;
            event.context = Token(event.context);
            event.list = Token(event.list);
            event.resource = Token(event.resource);
            sink(next, event);
            ++next;
        }
    }
    void Reset() noexcept {
        for (auto& slot : slots) slot.ready.store(false, std::memory_order_relaxed);
        next = used = 0;
        count.store(0, std::memory_order_relaxed);
    }
private:
    unsigned Token(std::uintptr_t value) noexcept {
        if (!value) return 0;
        for (unsigned i = 0; i < used; ++i) if (ids[i] == value) return i + 1;
        ids[used++] = value;
        return used;
    }
    struct Slot { std::atomic<bool> ready{false}; Event event{}; };
    std::array<Slot, capacity> slots{};
    std::array<std::uintptr_t, capacity * 3> ids{};
    std::atomic<unsigned> count{0};
    unsigned next = 0, used = 0;
};

inline bool Requested() noexcept {
    wchar_t value[2]{};
    return GetEnvironmentVariableW(L"CRIMSON_MOD_MENU_TRACE_XEFG", value, 2) == 1 && value[0] == L'1';
}

}
