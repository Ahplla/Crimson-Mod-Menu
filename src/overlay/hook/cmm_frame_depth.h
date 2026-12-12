// 文件用途：游戏深度缓冲的按需捕获——默认不装任何钩子，只有模组明确请求时才安装，
// 最后一个请求撤销时整体卸下并把资源放干净。
// File purpose: on-demand capture of the game's depth buffer — no hook is installed by default, they are
// installed only when a mod asks for depth, and the last request going away tears everything down.
#pragma once

#include <windows.h>

#include <d3d12.h>

#include <cstdint>
#include <string>

namespace cmm::frame_depth {

// 模组请求/取消请求：只有第一个请求会触发钩子安装，最后一个取消会触发卸载
// A mod asks for depth or withdraws; the first request installs the hooks and the last withdrawal removes them
bool Request(const std::string& mod_id);
void Release(const std::string& mod_id);
void ReleaseAll();
// 是否至少有一个模组在请求深度
// Whether at least one mod is asking for depth
bool Active();

// 该模组是否自己请求过深度：只有请求过的模组才能读取深度信息
// Whether this mod asked for depth itself; only a requesting mod may read depth info
bool RequestedBy(const std::string& mod_id);

// 绑定游戏设备：钩子只在有请求时安装，安装后用一次自检确认槽位正确，失败即整体放弃
// Bind the game device: hooks are installed only while a request exists, and one self-test confirms the
// slots are right; any failure gives up on the whole feature
bool EnsureInstalled(ID3D12Device* device);

// 本帧是否要抓取：按最小间隔节流，避免每帧都做一次全屏拷贝
// Whether this frame should capture: throttled by a minimum interval so not every frame pays a full copy
bool WantsCapture();

// 把屏障与拷贝写进给定的命令列表（由合成器在自己的命令列表里调用）
// Write the barrier and the copy into the given command list, called by the compositor on its own list
void EmitCopy(ID3D12GraphicsCommandList* list);

// 登记本次拷贝的完成点：fence 到达该值后采样才会读到新数据
// Register the completion point of this copy: sampling reads new data only after the fence reaches it
void RegisterCopy(ID3D12CommandQueue* queue, ID3D12Fence* fence, UINT64 value);

struct Info {
    // 深度图尺寸（与游戏后台缓冲一致）
    // Depth image size, matching the game's back buffer
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    // 是否已有可用的一帧深度
    // Whether one usable frame of depth exists
    bool valid = false;
    // 已完成的抓取次数，便于模组判断是否拿到新数据
    // Number of completed captures so a mod can tell whether it got fresh data
    std::uint32_t captures = 0;
};

Info GetInfo();

// 供合成器调用：绑定交换链后按后台缓冲尺寸准备拷贝缓冲，两次抓取之间还要等最小间隔
// Called by the compositor: prepare a readback buffer matching the back buffer after a swap-chain bind, and
// gate captures by the minimum interval
bool PrepareCapture(ID3D12Device* device, UINT width, UINT height);
bool IntervalElapsed();

// 屏幕像素坐标取样：返回 0..1 的设备深度，越界或没有数据时返回负数
// Sample one screen pixel: returns 0..1 device depth, or a negative value when out of range or empty
float SampleDepth(float pixel_x, float pixel_y);

// 需要翻转 Z 的游戏（D3D 常见的反向 Z）由模组自己决定，这里只给原始设备深度
// Games using reversed Z decide that themselves in the mod; this only reports raw device depth
} // namespace cmm::frame_depth
