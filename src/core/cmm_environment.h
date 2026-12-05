#pragma once

#include <cstdint>
#include <string>

// 本文件：诊断页使用的运行环境快照声明 —— 系统、CPU、内存、显卡、显示模式与游戏可执行文件信息
// This file: declares the runtime environment snapshot used by the diagnostics page — system, CPU, memory, graphics adapter, display mode and game executable information

namespace cmm {

struct EnvironmentSnapshot {
    // 系统与区域
    // System and locales
    std::string windows_version;
    std::string system_locale;
    // 处理器与内存（MiB）
    // Processor and memory (MiB)
    std::string cpu;
    std::uint64_t ram_total_mib = 0;
    std::uint64_t ram_available_mib = 0;
    // 首选显卡与显存（MiB）
    // Preferred graphics adapter and its VRAM (MiB)
    std::string gpu;
    std::uint64_t vram_mib = 0;
    // 主显示器当前模式
    // Current mode of the primary monitor
    std::uint32_t display_width = 0;
    std::uint32_t display_height = 0;
    std::uint32_t display_refresh_hz = 0;
    // 游戏可执行文件
    // Game executable
    std::string game_exe;
    std::string game_version;
};

// 采集一次环境快照；首次调用会枚举 DXGI 适配器，之后复用缓存
// Collect the environment snapshot once; the first call enumerates DXGI adapters and later calls reuse the cache
const EnvironmentSnapshot& GetEnvironmentSnapshot();

// 结束 cmm 命名空间。
// End the cmm namespace.
}
