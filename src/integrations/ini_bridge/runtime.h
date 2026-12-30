#pragma once

// 文件用途：INI 桥接的运行时生命周期（后台扫描、文件监听、注册与注销）
// File purpose: runtime lifecycle of the INI bridge (background scanning, file watching, registration and unregistration)

#include <string>

namespace cmm::ini_bridge {

#ifdef CMM_UNIT_TESTS
bool TestIniRetirement();
#endif

// 启动桥接后台线程；幂等
// Start the bridge background thread; idempotent
void Start();

// 停止桥接并注销全部 ini mod；幂等
// Stop the bridge and unregister all ini mods; idempotent
void Stop();

// 切换指定 INI 模组的“以文本方式编辑所有值”模式并刷新其设置页；找不到模组时返回 false
// Toggle "edit all values as text" mode for an INI mod and refresh its settings tab; returns false if not found
bool TogglePlainTextMode(const std::string& modId);

} // namespace cmm::ini_bridge
