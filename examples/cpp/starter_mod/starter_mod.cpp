// 极简 C++ 示例模组：演示使用 crimson::App、crimson::Setting 与 crimson::ModRunner 自动处理连接、持久化、线程安全、异常隔离与安全启动。
// Minimal C++ starter mod: demonstrates crimson::App, crimson::Setting and crimson::ModRunner for automatic connection, persistence, thread safety, exception containment and safe bootstrap.
#include "crimson_mod_menu.hpp"

#include <string>

namespace {

// 线程安全设置容器：游戏线程与菜单回调可随时并发读写，无数据竞争。
// Thread-safe setting containers: gameplay threads and menu callbacks can read and write concurrently without data races.
crimson::Setting<bool> g_enabled{true};
crimson::Setting<float> g_damage_scale{1.5f};
crimson::Setting<int> g_mode{0};
crimson::Setting<std::string> g_toggle_key{"F8"};
// 颜色设置保持 sRGB；HDR10 下宿主在线性空间合成菜单，模组无需自行处理传递函数。
// Color settings stay in sRGB; under HDR10 the host composites the menu in linear space,
// so mods must not apply their own gamma or transfer-function handling.
crimson::Setting<CrimsonColorRGBA> g_accent_color{CrimsonColorRGBA{255, 200, 80, 255}};

// 声明高层模组对象与加载器锁安全启动器。
// Declare the high-level mod object and the loader-lock-safe bootstrapper.
crimson::App g_app("starter_example_mod", "Starter Example Mod", "1.0.0", "Example Author");
crimson::ModRunner g_runner;
std::atomic<bool> g_startupDone{false};
std::atomic<HMODULE> g_registrationRef{nullptr};

// 托管 Hook 原函数指针示例（实际模组替换为真实游戏函数签名与特征码）。
// Example managed hook original pointer (replace with a real game signature and pattern in production mods).
using GameplayTickFn = void (*)(void*, float);
GameplayTickFn g_orig_tick = nullptr;

void DetourGameplayTick(void* self, float dt) {
    if (g_enabled.Get() && g_app.IsEnabled()) {
        // 在此处安全读取 g_damage_scale.Get() 与 g_mode.Get()。
        // Safely read g_damage_scale.Get() and g_mode.Get() here.
    }
    if (g_orig_tick) g_orig_tick(self, dt);
}

void RunStarterMod(const std::atomic<bool>& stop_requested) {
    struct FinishStartup {
        ~FinishStartup() { g_startupDone.store(true, std::memory_order_release); }
    } finish;
    if (stop_requested.load(std::memory_order_acquire)) return;

    // 1. 配置模组信息、多语言与宿主托管服务（日志轮转 + INI 持久化）。
    // 1. Configure metadata, localization and host-managed services (rotated logs and INI persistence).
    g_app.Description("Minimal example showing how crimson::App handles registration, persistence, thread safety and error containment.")
         .LocalizedInfo("zho-cn", "极简示例模组", "演示使用 crimson::App 自动处理注册、持久化、线程安全与异常隔离。")
         .EnableLogging(5, CRIMSON_LOG_INFO)
         .EnablePersistence();

    // 2. 声明页签、分组与控件，直接绑定线程安全的 Setting 容器。
    // 2. Declare tabs, sections and controls bound directly to thread-safe Setting containers.
    auto general = g_app.Tab("General", "General").Localized("zho-cn", "常规");
    auto main_sec = general.Section("Main", "Main Settings").Localized("zho-cn", "主要设置");

    main_sec.Toggle("Enabled", "Enable feature", g_enabled)
            .Localized("zho-cn", "启用功能", "主开关，关闭时暂停模组效果。")
            .Description("Master switch for the example feature.")
            .Tooltip("Toggle the mod effect immediately.")
            // 在轮盘上呈现为 ON/OFF 开关；状态在菜单外改变时（如热键）需手动同步。
            // Presented as an ON/OFF toggle on the radial wheel; sync manually when the
            // state changes outside menu input (e.g. the hotkey below).
            .RadialToggle("OFF", "ON")
            .OnBoolChange([](bool on) {
                g_app.UpdateRadialToggle("General", "Enabled", on);
                g_app.LogInfo(on ? "Feature enabled" : "Feature disabled", "settings");
            });

    main_sec.Slider("DamageScale", "Damage scale", g_damage_scale, 0.25f, 5.0f, 0.25f, "%.2fx")
            .Localized("zho-cn", "伤害倍率", "调整示例倍率。")
            .Description("Multiplier applied when the feature is enabled.");

    main_sec.Dropdown("Mode", "Behavior mode", g_mode, {"Balanced", "Aggressive", "Custom"})
            .Localized("zho-cn", "行为模式", "选择运行模式。");

    main_sec.Keybind("ToggleKey", "Quick toggle key", g_toggle_key)
            .Localized("zho-cn", "快捷切换热键", "游戏内快速切换功能开关。")
            .Hotkey("quick_toggle", [](const CrimsonHotkeyEvent& e) {
                (void)e;
                const bool next = !g_enabled.Get();
                g_app.SetBool("General", "Enabled", next);
                // SetBool 不触发 on_change，菜单外的状态改变要显式同步轮盘指示。
                // SetBool does not fire on_change, so sync the wheel indicator explicitly.
                g_app.UpdateRadialToggle("General", "Enabled", next);
                g_app.Toast(next ? "Starter feature ON" : "Starter feature OFF", "Starter Example Mod");
            });

    // 颜色控件演示：绑定线程安全的 Setting<CrimsonColorRGBA>，HDR 合成由宿主负责。
    // Color control demo: bound to a thread-safe Setting<CrimsonColorRGBA>; the host handles HDR compositing.
    main_sec.Color("AccentColor", "Accent color", g_accent_color)
            .Localized("zho-cn", "强调色", "演示颜色控件与 HDR 合成。")
            .OnColorChange([](CrimsonColorRGBA c) {
                (void)c;
                g_app.LogInfo("Accent color changed", "settings");
            });

    main_sec.Button("ConfirmDemo", "Reset to recommended", "Apply", [] {
                g_app.ShowDialog(
                    "Apply Recommended",
                    "Set damage scale to 1.50x and mode to Balanced?",
                    [](CrimsonDialogResult result) {
                        if (result == CRIMSON_DIALOG_YES) {
                            g_app.SetFloat("General", "DamageScale", 1.5f);
                            g_app.SetInt("General", "Mode", 0);
                            g_app.Toast("Recommended settings applied.");
                        }
                    },
                    "Apply",
                    "Cancel");
            })
            .Localized("zho-cn", "恢复推荐配置");

    // 3. 在工作线程等待宿主并启动（卸载请求到达时立即取消等待）。
    // 3. Wait for the host on the worker thread and start (cancels immediately if unloading begins).
    // ModRunner holds the DLL only until this worker exits. Keep another reference
    // while the host can call back, even if a loader drops its reference early.
    HMODULE held = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&g_app), &held)) return;
    g_registrationRef.store(held);
    if (!g_app.RequireAndStart(crimson::v1::kHostWaitDefault, &stop_requested)) {
        FreeLibrary(g_registrationRef.exchange(nullptr));
        return;
    }
    g_app.LogInfo("Starter Example Mod initialized", "lifecycle");

    // 4. 一行完成扫描与多模组安全挂钩（随模组启停自动暂停，Stop 时自动移除）。
    // 4. One-line scan and multi-mod safe hook (auto-pauses when mod is disabled, auto-removed on Stop).
    // g_app.ScanAndHook("48 89 5C 24 ?? 57 48 83 EC 20", &DetourGameplayTick, &g_orig_tick, "starter_tick");
}

} // namespace

// Call from the loader's control thread while it still owns a module reference.
// On FALSE, keep the DLL loaded and retry outside callbacks and the loader lock.
extern "C" __declspec(dllexport) BOOL StarterMod_Shutdown() noexcept {
    g_runner.Detach(nullptr);
    if (!g_startupDone.load(std::memory_order_acquire)) return FALSE;
    try {
        if (!g_app.TryStop()) return FALSE;
        if (HMODULE held = g_registrationRef.exchange(nullptr)) FreeLibrary(held);
        return TRUE;
    } catch (...) {
        return FALSE;
    }
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) return g_runner.Attach(module, &RunStarterMod) ? TRUE : FALSE;
    if (reason == DLL_PROCESS_DETACH) g_runner.Detach(reserved);
    return TRUE;
}
