#pragma once

#include <cstdint>
#include <mutex>

namespace cmm::hook {

// 只有应用链继续提交而原生链持续缺席时才回退。两条链一起暂停不改变合成目标。
// Fall back only when the app continues presenting without the native chain. A shared pause preserves the target.
struct NativePresentActivity {
    std::uint64_t lastNative = 0;
    std::uint64_t firstUnanswered = 0;

    void Native(std::uint64_t now) noexcept {
        lastNative = now;
        firstUnanswered = 0;
    }

    bool App(std::uint64_t now) noexcept {
        if (!lastNative) return false;
        if (!firstUnanswered) firstUnanswered = now;
        return now <= firstUnanswered || now - firstUnanswered <= 5000;
    }
};

// 同一把锁发布与读取完整帧快照，拒绝辅助窗口和代理原生呈现入口。
// Publish and read a complete frame under one lock, rejecting auxiliary windows and native proxy presents.
class FrameStats {
public:
    struct Snapshot {
        std::uint64_t index = 0;
        std::int64_t qpc = 0;
        double frequency = 0.0;
        float seconds = 0.0f;
        float rawSeconds = 0.0f;
    };

    bool Record(std::uintptr_t chain, std::uintptr_t window, std::uintptr_t gameWindow,
                bool nativeProxy, std::int64_t qpc, std::int64_t frequency, Snapshot* recorded = nullptr) {
        if (!chain || !gameWindow || window != gameWindow || nativeProxy || qpc <= 0 || frequency <= 0) return false;
        std::lock_guard lock(mutex_);
        if (qpc <= frame_.qpc && frame_.frequency == static_cast<double>(frequency)) return false;
        double seconds = 0.0;
        if (chain_ == chain && frame_.qpc > 0 && frame_.frequency == static_cast<double>(frequency))
            seconds = static_cast<double>(qpc - frame_.qpc) / static_cast<double>(frequency);
        frame_.rawSeconds = seconds > 0.0 ? static_cast<float>(seconds) : 0.0f;
        frame_.seconds = seconds > 0.0 && seconds <= 1.0 ? static_cast<float>(seconds) : 0.0f;
        frame_.qpc = qpc;
        frame_.frequency = static_cast<double>(frequency);
        ++frame_.index;
        chain_ = chain;
        if (recorded) *recorded = frame_;
        return true;
    }

    Snapshot Read() const {
        std::lock_guard lock(mutex_);
        return frame_;
    }

    void Reset() {
        std::lock_guard lock(mutex_);
        frame_ = {};
        chain_ = 0;
    }

private:
    mutable std::mutex mutex_;
    Snapshot frame_;
    std::uintptr_t chain_ = 0;
};

// 结束钩子命名空间。
// End the hook namespace.
}
