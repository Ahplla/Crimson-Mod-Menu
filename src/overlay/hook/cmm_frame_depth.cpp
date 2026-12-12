// 文件用途：游戏深度缓冲的按需捕获实现——两个钩子（深度视图创建、资源屏障）只在模组请求后安装，
// 抓取时把游戏那张与后台缓冲同尺寸的深度整幅拷进可读缓冲，供模组按屏幕像素取样。
// File purpose: on-demand depth capture implementation — two hooks (depth view creation, resource barrier)
// installed only after a mod asks, and a capture copies the game's back-buffer-sized depth into a readback
// buffer so a mod can sample it per screen pixel.
#include "cmm_frame_depth.h"

#include "../../core/cmm_com_release.h"
#include "../../core/cmm_log.h"
#include "cmm_function_hooks.h"

#include <algorithm>
#include <cstring>
#include <mutex>
#include <set>
#include <vector>

namespace cmm::frame_depth {
namespace {

// 槽位与工具链 d3d12.h 的 vtbl 顺序一致：ID3D12Device 的 CreateDepthStencilView 是第 21 槽，
// ID3D12GraphicsCommandList 的 ResourceBarrier 是第 26 槽；安装后用一次自检确认，错了就整体放弃
// Slots follow the vtbl order in the toolchain's d3d12.h: CreateDepthStencilView is slot 21 of
// ID3D12Device and ResourceBarrier is slot 26 of ID3D12GraphicsCommandList; a self-test after installation
// confirms them, and any mismatch gives the whole feature up
constexpr std::size_t kDeviceCreateDepthStencilViewSlot = 21;
constexpr std::size_t kListResourceBarrierSlot = 26;

// 两次抓取之间的最小间隔：遮挡判定不需要每帧都新，节流后开销可以忽略
// Minimum interval between captures: occlusion does not need a fresh image every frame, so throttling keeps
// the cost negligible
constexpr ULONGLONG kCaptureIntervalMs = 100;

// 同时跟踪的深度候选上限：游戏的阴影图与后处理深度很多，只留少数几张
// Cap on tracked depth candidates: games have many shadow and post-process depths, so keep only a few
constexpr std::size_t kMaxCandidates = 8;

using CreateDepthStencilViewFn = void(STDMETHODCALLTYPE*)(ID3D12Device*, ID3D12Resource*,
                                                          const D3D12_DEPTH_STENCIL_VIEW_DESC*,
                                                          D3D12_CPU_DESCRIPTOR_HANDLE);
using ResourceBarrierFn = void(STDMETHODCALLTYPE*)(ID3D12GraphicsCommandList*, UINT,
                                                   const D3D12_RESOURCE_BARRIER*);

CreateDepthStencilViewFn g_originalCreateDsv = nullptr;
ResourceBarrierFn g_originalResourceBarrier = nullptr;
void* g_originalCreateDsvRaw = nullptr;
void* g_originalResourceBarrierRaw = nullptr;
hook::FunctionHook g_createDsvHook{};
hook::FunctionHook g_barrierHook{};

struct Candidate {
    ID3D12Resource* resource = nullptr;
    UINT width = 0;
    UINT height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    bool state_known = false;
    UINT order = 0;
};

std::mutex g_lock;
std::set<std::string> g_requests;
std::vector<Candidate> g_candidates;
UINT g_candidateOrder = 0;
bool g_hooksInstalled = false;
bool g_unavailable = false;
bool g_teardownPending = false;
// 自检计数：钩子真的被调用过才认为槽位正确
// Self-test counters: a slot counts as correct only once the hook was really entered
UINT g_selfTestDsv = 0;
UINT g_selfTestBarrier = 0;

ID3D12Resource* g_readback = nullptr;
void* g_mapped = nullptr;
UINT g_rowPitch = 0;
UINT g_width = 0;
UINT g_height = 0;
UINT g_captureRowPitch = 0;
// 抓取进行中：此时不做新的拷贝，也不允许读，避免读到 GPU 正在写的内容
// A capture is in flight: no new copy is started and reads are refused so nobody reads what the GPU is writing
bool g_copyPending = false;
UINT64 g_pendingFenceValue = 0;
ID3D12Fence* g_pendingFence = nullptr;
bool g_haveFrame = false;
UINT32 g_captures = 0;
ULONGLONG g_lastCaptureTick = 0;
const char* g_unavailableReason = nullptr;

// 读取 COM 对象 vtable 的第 index 槽，读取前先确认可读
// Read slot `index` of a COM object's vtable, checking readability first
void* ReadSlot(void* instance, std::size_t index) {
    if (!instance) return nullptr;
    void** vtable = *reinterpret_cast<void***>(instance);
    if (!vtable) return nullptr;
    return vtable[index];
}

bool SupportedFormat(DXGI_FORMAT format) {
    // 只有 32 位浮点深度能直接按 R32 拷贝；D24 系列没有可用的拷贝通路，直接放弃
    // Only 32-bit float depth copies directly as R32; the D24 family has no usable copy path, so it is dropped
    return format == DXGI_FORMAT_D32_FLOAT || format == DXGI_FORMAT_R32_FLOAT;
}

void ReleaseCandidatesLocked() {
    for (auto& candidate : g_candidates) SafeRelease(&candidate.resource);
    g_candidates.clear();
}

void RecordCandidateLocked(ID3D12Resource* resource, const D3D12_DEPTH_STENCIL_VIEW_DESC* desc) {
    if (!resource) return;
    for (const auto& candidate : g_candidates) {
        if (candidate.resource == resource) return;
    }
    const D3D12_RESOURCE_DESC resourceDesc = resource->GetDesc();
    if (resourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D) return;
    // 联合深度视图的格式可能是 D32_FLOAT_S8X24，取资源本体的格式判断能否拷贝
    // A combined depth view may carry D32_FLOAT_S8X24, so the resource's own format decides copyability
    if (!SupportedFormat(resourceDesc.Format)) return;
    if (g_candidates.size() >= kMaxCandidates) {
        // 超出上限时丢掉最早记录的一张，保持跟踪表很小
        // Past the cap drop the oldest entry so the table stays small
        SafeRelease(&g_candidates.front().resource);
        g_candidates.erase(g_candidates.begin());
    }
    Candidate candidate;
    candidate.resource = resource;
    resource->AddRef();
    candidate.width = static_cast<UINT>(resourceDesc.Width);
    candidate.height = resourceDesc.Height;
    candidate.format = resourceDesc.Format;
    candidate.order = ++g_candidateOrder;
    // 深度视图只在渲染时创建，因此刚记录的这张大概率会进入 DEPTH_WRITE，状态由屏障钩子补齐
    // A depth view is created right before rendering, so this entry most likely enters DEPTH_WRITE and the
    // barrier hook fills the exact state in
    (void)desc;
    g_candidates.push_back(candidate);
}

void STDMETHODCALLTYPE HookCreateDepthStencilView(ID3D12Device* device, ID3D12Resource* resource,
                                                  const D3D12_DEPTH_STENCIL_VIEW_DESC* desc,
                                                  D3D12_CPU_DESCRIPTOR_HANDLE handle) {
    ++g_selfTestDsv;
    if (g_originalCreateDsv) g_originalCreateDsv(device, resource, desc, handle);
    if (!resource) return;
    std::lock_guard<std::mutex> lock(g_lock);
    RecordCandidateLocked(resource, desc);
}

void STDMETHODCALLTYPE HookResourceBarrier(ID3D12GraphicsCommandList* list, UINT count,
                                           const D3D12_RESOURCE_BARRIER* barriers) {
    ++g_selfTestBarrier;
    if (g_originalResourceBarrier) g_originalResourceBarrier(list, count, barriers);
    if (!count || !barriers) return;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_candidates.empty()) return;
    for (UINT i = 0; i < count; ++i) {
        const D3D12_RESOURCE_BARRIER& barrier = barriers[i];
        if (barrier.Type != D3D12_RESOURCE_BARRIER_TYPE_TRANSITION) continue;
        if ((barrier.Flags & D3D12_RESOURCE_BARRIER_FLAG_BEGIN_ONLY) != 0) continue;
        for (auto& candidate : g_candidates) {
            if (candidate.resource != barrier.Transition.pResource) continue;
            candidate.state = barrier.Transition.StateAfter;
            candidate.state_known = true;
        }
    }
}

// 选一张与后台缓冲同尺寸、状态已知的深度；有多个时取最新记录的那个
// Pick a depth that matches the back buffer with a known state; the newest entry wins when several match
Candidate* PickLocked(UINT backBufferWidth, UINT backBufferHeight) {
    Candidate* best = nullptr;
    for (auto& candidate : g_candidates) {
        if (!candidate.resource || !candidate.state_known) continue;
        if (candidate.width != backBufferWidth || candidate.height != backBufferHeight) continue;
        if (!best || candidate.order > best->order) best = &candidate;
    }
    return best;
}

void ReleaseCaptureResourcesLocked() {
    if (g_mapped && g_readback) {
        D3D12_RANGE range{0, 0};
        g_readback->Unmap(0, &range);
        g_mapped = nullptr;
    }
    SafeRelease(&g_readback);
    SafeRelease(&g_pendingFence);
    g_rowPitch = 0;
    g_width = 0;
    g_height = 0;
    g_copyPending = false;
    g_haveFrame = false;
    g_pendingFenceValue = 0;
}

bool CreateCaptureResourcesLocked(ID3D12Device* device, UINT width, UINT height) {
    if (g_readback && g_width == width && g_height == height) return true;
    ReleaseCaptureResourcesLocked();
    if (!device || !width || !height) return false;
    const UINT rowPitch = width * 4u;
    const UINT64 total = static_cast<UINT64>(rowPitch) * height;
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_READBACK;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = total;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.Format = DXGI_FORMAT_UNKNOWN;
    desc.SampleDesc = {1, 0};
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                               D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                               __uuidof(ID3D12Resource),
                                               reinterpret_cast<void**>(&g_readback))) ||
        !g_readback) {
        return false;
    }
    const D3D12_RANGE readRange{0, 0};
    if (FAILED(g_readback->Map(0, &readRange, &g_mapped)) || !g_mapped) {
        SafeRelease(&g_readback);
        g_mapped = nullptr;
        return false;
    }
    g_width = width;
    g_height = height;
    g_rowPitch = rowPitch;
    g_captureRowPitch = rowPitch;
    return true;
}

void TeardownLocked() {
    ReleaseCaptureResourcesLocked();
    ReleaseCandidatesLocked();
    ++g_candidateOrder;
}

bool InstallHooks(ID3D12Device* device) {
    void* deviceVtable = device ? *reinterpret_cast<void***>(device) : nullptr;
    if (!deviceVtable) return false;
    void* createDsvTarget = ReadSlot(device, kDeviceCreateDepthStencilViewSlot);
    if (!createDsvTarget) return false;

    // 命令列表的槽位要一个真实实例：自己建一条，用完即释放
    // The command-list slot needs a real instance: create one, read the slot, release it
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                             __uuidof(ID3D12CommandAllocator),
                                             reinterpret_cast<void**>(&allocator))) ||
        !allocator) {
        return false;
    }
    if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
                                         __uuidof(ID3D12GraphicsCommandList),
                                         reinterpret_cast<void**>(&list))) ||
        !list) {
        SafeRelease(&allocator);
        return false;
    }
    void* barrierTarget = ReadSlot(list, kListResourceBarrierSlot);

    g_createDsvHook.target = createDsvTarget;
    g_createDsvHook.original = &g_originalCreateDsvRaw;
    g_createDsvHook.replacement = reinterpret_cast<void*>(&HookCreateDepthStencilView);
    g_barrierHook.target = barrierTarget;
    g_barrierHook.original = &g_originalResourceBarrierRaw;
    g_barrierHook.replacement = reinterpret_cast<void*>(&HookResourceBarrier);
    std::vector<hook::FunctionHookRequest> requests{
        {&g_createDsvHook, createDsvTarget, reinterpret_cast<void*>(&HookCreateDepthStencilView),
         &g_originalCreateDsvRaw},
        {&g_barrierHook, barrierTarget, reinterpret_cast<void*>(&HookResourceBarrier),
         &g_originalResourceBarrierRaw},
    };
    g_originalCreateDsv = reinterpret_cast<CreateDepthStencilViewFn>(g_originalCreateDsvRaw);
    g_originalResourceBarrier = reinterpret_cast<ResourceBarrierFn>(g_originalResourceBarrierRaw);
    const bool installed = barrierTarget && hook::InstallFunctionHooks(requests);
    if (!installed) {
        SafeRelease(&allocator);
        SafeRelease(&list);
        return false;
    }
    g_originalCreateDsv = reinterpret_cast<CreateDepthStencilViewFn>(g_originalCreateDsvRaw);
    g_originalResourceBarrier = reinterpret_cast<ResourceBarrierFn>(g_originalResourceBarrierRaw);

    // 自检：用自己造的一对资源走一遍两个钩子，两个都进得去才认为槽位正确
    // Self-test: run both hooks once with our own resources; only when both are entered are the slots right
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC depthDesc{};
    depthDesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    depthDesc.Width = 16;
    depthDesc.Height = 16;
    depthDesc.DepthOrArraySize = 1;
    depthDesc.MipLevels = 1;
    depthDesc.Format = DXGI_FORMAT_D32_FLOAT;
    depthDesc.SampleDesc = {1, 0};
    depthDesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;
    ID3D12Resource* probe = nullptr;
    const D3D12_CLEAR_VALUE clear{DXGI_FORMAT_D32_FLOAT, {1.0f, 0}};
    const UINT dsvBefore = g_selfTestDsv;
    const UINT barrierBefore = g_selfTestBarrier;
    if (SUCCEEDED(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &depthDesc,
                                                  D3D12_RESOURCE_STATE_DEPTH_WRITE, &clear,
                                                  __uuidof(ID3D12Resource),
                                                  reinterpret_cast<void**>(&probe))) &&
        probe) {
        D3D12_DEPTH_STENCIL_VIEW_DESC dsvDesc{};
        dsvDesc.Format = DXGI_FORMAT_D32_FLOAT;
        dsvDesc.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
        // 自检必须给真实描述符：钩子会把调用原样转给原函数，传空句柄会直接写坏地址
        // The self-test needs a real descriptor: the hook forwards the call untouched, and a null handle would
        // write to a bad address
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
        heapDesc.NumDescriptors = 1;
        ID3D12DescriptorHeap* dsvHeap = nullptr;
        const bool heapOk = SUCCEEDED(device->CreateDescriptorHeap(
            &heapDesc, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&dsvHeap))) &&
            dsvHeap;
        if (heapOk) {
            device->CreateDepthStencilView(probe, &dsvDesc, dsvHeap->GetCPUDescriptorHandleForHeapStart());
            SafeRelease(&dsvHeap);
        }
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition = {probe, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                              D3D12_RESOURCE_STATE_DEPTH_WRITE, D3D12_RESOURCE_STATE_COPY_SOURCE};
        list->ResourceBarrier(1, &barrier);
        SafeRelease(&probe);
    }
    const bool dsvOk = g_selfTestDsv != dsvBefore;
    const bool barrierOk = g_selfTestBarrier != barrierBefore;
    list->Close();
    SafeRelease(&allocator);
    SafeRelease(&list);
    if (!dsvOk || !barrierOk) {
        std::vector<hook::FunctionHook*> installedHooks{&g_createDsvHook, &g_barrierHook};
        hook::RemoveFunctionHooks(installedHooks);
        g_originalCreateDsv = nullptr;
        g_originalResourceBarrier = nullptr;
        g_unavailableReason = dsvOk ? "resource barrier slot not entered" : "depth view slot not entered";
        return false;
    }
    // 自检阶段记录下来的那张 16x16 探针深度没有意义，清掉
    // The 16x16 probe depth recorded during the self-test is meaningless, so drop it
    {
        std::lock_guard<std::mutex> lock(g_lock);
        ReleaseCandidatesLocked();
    }
    LogInfo("frame_depth: capture hooks installed (dsv slot=%zu, barrier slot=%zu)",
            kDeviceCreateDepthStencilViewSlot, kListResourceBarrierSlot);
    return true;
}

void RemoveHooks() {
    if (!g_hooksInstalled) return;
    std::vector<hook::FunctionHook*> hooks{&g_createDsvHook, &g_barrierHook};
    hook::RemoveFunctionHooks(hooks);
    g_originalCreateDsv = nullptr;
    g_originalResourceBarrier = nullptr;
    g_hooksInstalled = false;
    std::lock_guard<std::mutex> lock(g_lock);
    TeardownLocked();
    LogInfo("frame_depth: capture hooks removed");
}

} // namespace

bool Request(const std::string& mod_id) {
    if (mod_id.empty()) return false;
    std::lock_guard<std::mutex> lock(g_lock);
    g_requests.insert(mod_id);
    return true;
}

void Release(const std::string& mod_id) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_requests.erase(mod_id);
    if (g_requests.empty()) g_teardownPending = true;
}

void ReleaseAll() {
    std::lock_guard<std::mutex> lock(g_lock);
    g_requests.clear();
    g_teardownPending = true;
}

bool Active() {
    std::lock_guard<std::mutex> lock(g_lock);
    return !g_requests.empty();
}

bool RequestedBy(const std::string& mod_id) {
    if (mod_id.empty()) return false;
    std::lock_guard<std::mutex> lock(g_lock);
    return g_requests.find(mod_id) != g_requests.end();
}

bool EnsureInstalled(ID3D12Device* device) {
    bool teardown = false;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_requests.empty()) {
            if (!g_teardownPending) return false;
            g_teardownPending = false;
            teardown = true;
        } else if (g_unavailable) {
            return false;
        } else if (g_hooksInstalled) {
            return true;
        }
    }
    // 卸载在锁外完成，避免与钩子内部路径互相等待
    // Removal happens outside the lock so it cannot deadlock with the hook paths
    if (teardown) {
        RemoveHooks();
        return false;
    }
    if (!device) return false;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_requests.empty() || g_unavailable) return false;
    }
    g_hooksInstalled = InstallHooks(device);
    if (!g_hooksInstalled) {
        g_unavailable = true;
        LogError("frame_depth: capture hooks unavailable (%s); mods get no depth",
                 g_unavailableReason ? g_unavailableReason : "hook install failed");
    }
    return g_hooksInstalled;
}

bool WantsCapture() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_requests.empty() || !g_hooksInstalled || g_unavailable) return false;
    if (!g_readback) return true;
    // 上一帧的拷贝还没完成就不开新的，既保证读到完整数据，也不让队列越积越深
    // No new copy while the previous one is in flight: reads stay complete and the queue never deepens
    return !g_copyPending;
}

void EmitCopy(ID3D12GraphicsCommandList* list) {
    if (!list) return;
    ID3D12Resource* depth = nullptr;
    D3D12_RESOURCE_STATES from = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    UINT width = 0;
    UINT height = 0;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (!g_readback || g_copyPending || g_requests.empty()) return;
        Candidate* candidate = nullptr;
        // 与后台缓冲同尺寸：调用方在 RegisterCopy 之前不知道尺寸，这里用已创建好的拷贝缓冲尺寸配对
        // Match the back buffer size: the caller cannot know it before RegisterCopy, so the already created
        // readback size is used for the pairing
        candidate = PickLocked(g_width, g_height);
        if (!candidate) return;
        depth = candidate->resource;
        from = candidate->state;
        width = candidate->width;
        height = candidate->height;
        g_copyPending = true;
        g_haveFrame = false;
        g_lastCaptureTick = GetTickCount64();
    }
    D3D12_RESOURCE_BARRIER toCopy{};
    toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    toCopy.Transition = {depth, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from,
                         D3D12_RESOURCE_STATE_COPY_SOURCE};
    list->ResourceBarrier(1, &toCopy);
    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = g_readback;
    dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    dst.PlacedFootprint.Offset = 0;
    dst.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R32_FLOAT;
    dst.PlacedFootprint.Footprint.Width = width;
    dst.PlacedFootprint.Footprint.Height = height;
    dst.PlacedFootprint.Footprint.Depth = 1;
    dst.PlacedFootprint.Footprint.RowPitch = g_captureRowPitch;
    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = depth;
    src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    src.SubresourceIndex = 0;
    list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    D3D12_RESOURCE_BARRIER back{};
    back.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    back.Transition = {depth, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES,
                       D3D12_RESOURCE_STATE_COPY_SOURCE, from};
    list->ResourceBarrier(1, &back);
}

void RegisterCopy(ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value) {
    (void)queue;
    if (!fence) {
        std::lock_guard<std::mutex> lock(g_lock);
        g_copyPending = false;
        return;
    }
    fence->AddRef();
    std::lock_guard<std::mutex> lock(g_lock);
    SafeRelease(&g_pendingFence);
    g_pendingFence = fence;
    g_pendingFenceValue = value;
}

Info GetInfo() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_copyPending && g_pendingFence &&
        g_pendingFence->GetCompletedValue() >= g_pendingFenceValue) {
        // 拷贝已完成：本帧数据可以读了，允许下一帧再抓
        // The copy completed: this frame is readable and the next capture may start
        g_copyPending = false;
        g_haveFrame = true;
        ++g_captures;
    }
    Info info;
    info.width = g_width;
    info.height = g_height;
    info.valid = g_haveFrame && g_mapped != nullptr;
    info.captures = g_captures;
    return info;
}

float SampleDepth(float pixel_x, float pixel_y) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_mapped || !g_haveFrame || g_width == 0 || g_height == 0) return -1.0f;
    if (pixel_x < 0.0f || pixel_y < 0.0f) return -1.0f;
    const auto x = static_cast<UINT>(pixel_x);
    const auto y = static_cast<UINT>(pixel_y);
    if (x >= g_width || y >= g_height) return -1.0f;
    const auto* row = static_cast<const unsigned char*>(g_mapped) +
                      static_cast<std::size_t>(y) * g_rowPitch;
    const float value = *reinterpret_cast<const float*>(row + static_cast<std::size_t>(x) * 4u);
    if (!(value >= 0.0f)) return -1.0f;
    return value;
}

// 供合成器调用：在绑定交换链时准备好与后台缓冲同尺寸的拷贝缓冲
// Called by the compositor: prepare a readback buffer that matches the back buffer when binding a swap chain
bool PrepareCapture(ID3D12Device* device, UINT width, UINT height) {
    if (!device || !width || !height) return false;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_requests.empty() || !g_hooksInstalled) return false;
    return CreateCaptureResourcesLocked(device, width, height);
}

// 供合成器调用：两次抓取之间要等的最小间隔是否已过
// Called by the compositor: whether the minimum interval between captures has elapsed
bool IntervalElapsed() {
    std::lock_guard<std::mutex> lock(g_lock);
    const ULONGLONG now = GetTickCount64();
    if (g_lastCaptureTick != 0 && now - g_lastCaptureTick < kCaptureIntervalMs) return false;
    return true;
}

} // namespace cmm::frame_depth
