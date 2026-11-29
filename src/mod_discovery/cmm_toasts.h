#pragma once
#include "crimson_mod_menu_api.h"
#include <atomic>
#include <memory>
#include <string>

namespace cmm {
// 请求只保存宿主拥有的文本和标量，不保存模组地址或回调。
// Requests hold only host-owned strings and scalars, never mod pointers or callbacks.
struct ToastRequest {
    CrimsonToastHandle handle = 0;
    std::string mod_id, title, subtitle, message;
    uint32_t style = CRIMSON_TOAST_SHORT;
    uint32_t duration_ms = 3000, fade_in_ms = 500, fade_out_ms = 500;
    std::atomic<bool> cancelled{false};
    // 仅在注册表锁内访问，绘制只读取 ToastFrame 快照。
    // Access only under the registry lock; rendering reads only the ToastFrame snapshot.
    bool dismiss_requested = false;
};
struct ToastFrame {
    std::shared_ptr<const ToastRequest> request;
    uint64_t elapsed_ms = 0;
    float dismissal_opacity = 1;
};
}
