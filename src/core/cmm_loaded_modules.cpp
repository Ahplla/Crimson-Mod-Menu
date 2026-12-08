#include "core/cmm_loaded_modules.h"

#include "core/cmm_log.h"
#include "crimson_mod_menu_version.h"

#include <psapi.h>
#include <winternl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <format>
#include <mutex>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace cmm {
namespace {

constexpr std::size_t kMaximumQueuedEvents = 4096;
constexpr std::size_t kModuleEventsPerWrite = 64;
constexpr std::size_t kMaximumEventPathLength = 4096;
constexpr std::size_t kMaximumKnownModulePaths = 16384;

// 私有 ntdll 加载通知结构必须与 Windows 布局一致
// The private ntdll loader notification structures must match the Windows layout
struct ModuleNotificationData {
    std::uint32_t flags;
    const UNICODE_STRING* full_name;
    const UNICODE_STRING* base_name;
    void* base;
    std::uint32_t size;
};

using RegisterLdrNotificationFn = LONG(NTAPI*)(
    std::uint32_t, void(NTAPI*)(std::uint32_t,
        const ModuleNotificationData*, void*), void*, void**);
using UnregisterLdrNotificationFn = LONG(NTAPI*)(void*);

std::mutex g_state_mutex;
std::condition_variable g_writer_wake;
std::mutex g_known_mutex;
std::mutex g_notification_mutex;
// 多个队列的锁顺序固定为状态、加载通知、已知路径
// The fixed queue lock order is state, loader notification, then known paths
std::atomic<bool> g_accepting{false};
std::atomic<bool> g_active{false};
std::atomic<bool> g_initialized{false};
std::atomic<bool> g_event_dropped{false};
std::atomic<HANDLE> g_wake_event{nullptr};
std::wstring g_inventory_path;
void* g_ldr_notification = nullptr;
UnregisterLdrNotificationFn g_unregister_loader_notification = nullptr;
// 路径索引只用于区分首次加载与卸载后的重新加载
// The path index distinguishes first loads from reloads after unloading
std::unordered_set<std::wstring> g_known_module_paths;
std::deque<LoadedModuleEvent> g_events;
HANDLE g_writer_thread = nullptr;
std::atomic<std::uint64_t> g_queued_events{0};

std::wstring WideLower(std::wstring_view text) {
    std::wstring result(text);
    if (!result.empty()) {
        CharLowerBuffW(result.data(), static_cast<DWORD>(result.size()));
    }
    return result;
}

std::string Utf8(std::wstring_view text) {
    if (text.empty()) return {};
    const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(),
        static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string result(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(),
        static_cast<int>(text.size()), result.data(), length,
        nullptr, nullptr);
    return result;
}

std::wstring UtcTimestamp() {
    SYSTEMTIME time{};
    GetSystemTime(&time);
    return std::format(
        L"{:04}-{:02}-{:02}T{:02}:{:02}:{:02}.{:03}Z",
        time.wYear, time.wMonth, time.wDay, time.wHour, time.wMinute,
        time.wSecond, time.wMilliseconds);
}

std::wstring Hex(std::uintptr_t value) {
    return std::format(L"0x{:X}",
        static_cast<unsigned long long>(value));
}

std::wstring SanitizeField(std::wstring text) {
    for (wchar_t& character : text) {
        if (character < 0x20 || character == 0x7f || character == L';' ||
            character == L'/') {
            character = L',';
        }
    }
    return text;
}

std::wstring ModulePath(HMODULE module) {
    std::array<wchar_t, 32768> text{};
    const DWORD length = GetModuleFileNameW(
        module, text.data(), static_cast<DWORD>(text.size()));
    if (length == 0 || length >= text.size()) return {};
    return std::wstring(text.data(), length);
}

std::wstring BaseName(std::wstring_view path) {
    const std::size_t separator = path.find_last_of(L"\\/");
    return std::wstring(path.substr(
        separator == std::wstring_view::npos ? 0 : separator + 1));
}

bool HasTrackedExtension(std::wstring_view path) {
    const std::wstring name = WideLower(BaseName(path));
    return name.ends_with(L".dll") || name.ends_with(L".asi") ||
           name.ends_with(L".exe");
}

std::wstring ModuleKind(std::wstring_view path) {
    const std::wstring name = WideLower(BaseName(path));
    if (name.ends_with(L".dll")) return L"DLL";
    if (name.ends_with(L".asi")) return L"ASI";
    if (name.ends_with(L".exe")) return L"EXE";
    return L"IMAGE";
}

bool ReadUtf16Path(const UNICODE_STRING* value, std::wstring* output) {
    if (!value || !value->Buffer || value->Length == 0 ||
        value->Length % sizeof(wchar_t) != 0) {
        return false;
    }
    output->assign(value->Buffer, value->Length / sizeof(wchar_t));
    return true;
}

bool ReadUtf16Name(const UNICODE_STRING* value, wchar_t* output,
                   std::size_t capacity, std::size_t* length) {
    if (!value || !value->Buffer || !output || !length ||
        value->Length == 0 || value->Length % sizeof(wchar_t) != 0) {
        return false;
    }
    const std::size_t count = value->Length / sizeof(wchar_t);
    if (count >= capacity) return false;
    std::memcpy(output, value->Buffer, value->Length);
    *length = count;
    return true;
}

bool ReadUtf16Name(const UNICODE_STRING* value, std::wstring* output) {
    return ReadUtf16Path(value, output);
}

// 已知路径用于识别卸载后重新加载；首次记录不等待其他线程释放模块路径表
// Known paths identify a later reload; first records do not wait for another thread to release the path table
bool ClaimModule(std::wstring_view path) {
    const std::wstring key = WideLower(path);
    std::unique_lock<std::mutex> lock(g_known_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return true;
    if (g_known_module_paths.contains(key)) {
        g_event_dropped.store(true, std::memory_order_release);
        return false;
    }
    if (g_known_module_paths.size() >= kMaximumKnownModulePaths) {
        g_event_dropped.store(true, std::memory_order_release);
        return false;
    }
    g_known_module_paths.insert(std::move(key));
    return true;
}

void ForgetModule(std::wstring_view path) {
    const std::wstring key = WideLower(path);
    std::unique_lock<std::mutex> lock(g_known_mutex, std::try_to_lock);
    if (!lock.owns_lock()) return;
    g_known_module_paths.erase(key);
}

// 加载器通知只复制有界名称与路径并向写线程入队，分配失败不得越过回调边界
// The loader notification copies only bounded names and paths before queuing, and allocation failures never cross the callback boundary
void QueueModuleEvent(const ModuleNotificationData& data) noexcept {
    // 通知状态未启用时不再访问共享队列或事件句柄
    // Do not access the shared queue or event handle when notification state is disabled
    if (!g_active.load(std::memory_order_acquire)) return;
    std::unique_lock<std::mutex> notification_lock(
        g_notification_mutex, std::try_to_lock);
    if (!notification_lock.owns_lock()) return;
    if (!g_active.load(std::memory_order_acquire)) return;
    try {
        LoadedModuleEvent event{};
        ReadUtf16Name(data.full_name, event.path,
            kMaximumEventPathLength, &event.path_length);
        if (event.path_length == 0) {
            // 完整路径缺失时只记录有界模块名
            // Record only the bounded module name when the full path is absent
            std::wstring name;
            if (!ReadUtf16Name(data.base_name, &name)) return;
            if (name.size() >= kMaximumEventPathLength) return;
            std::memcpy(event.path, name.data(),
                name.size() * sizeof(wchar_t));
            event.path_length = name.size();
        }
        const std::wstring_view path(event.path, event.path_length);
    if (!data.base || !HasTrackedExtension(path)) return;
        if (path.empty() || !ClaimModule(path)) return;
        event.base = reinterpret_cast<ULONG_PTR>(data.base);
        event.image_size = data.size;
        event.loader_flags = data.flags;
        {
            std::lock_guard<std::mutex> lock(g_state_mutex);
            if (!g_accepting.load(std::memory_order_acquire)) return;
            if (g_events.size() >= kMaximumQueuedEvents) {
                g_event_dropped.store(true, std::memory_order_release);
                ForgetModule(path);
                return;
            }
            try {
                g_events.push_back(event);
                g_queued_events.fetch_add(1,
                    std::memory_order_relaxed);
            } catch (...) {
                // 记录失败时撤销占位，稍后重新加载仍可被记录
                // Undo the claim on failure so a later reload can still be recorded
                g_event_dropped.store(true, std::memory_order_release);
                ForgetModule(path);
            }
        }
        if (HANDLE wake = g_wake_event.load(std::memory_order_acquire)) {
            SetEvent(wake);
        }
    } catch (...) {
        // 分配失败不能从加载器通知越过宿主边界
        // An allocation failure must not cross the host boundary from the loader notification
        g_event_dropped.store(true, std::memory_order_release);
    }
}

void ForgetModuleFromNotification(
    const ModuleNotificationData& data) noexcept {
    std::unique_lock<std::mutex> notification_lock(
        g_notification_mutex, std::try_to_lock);
    if (!notification_lock.owns_lock()) return;
    try {
        std::wstring path;
        if (ReadUtf16Path(data.full_name, &path)) {
            ForgetModule(path);
        }
    } catch (...) {
        // 路径分配失败时保留已知路径，后续装卸仍由路径表去重
        // Keep the known path when allocation fails; subsequent loads remain de-duplicated by the path table
    }
}

void WriteOne(HANDLE file, std::wstring_view text) {
    if (file == INVALID_HANDLE_VALUE || text.empty()) return;
    const std::string encoded = Utf8(text);
    std::size_t offset = 0;
    while (offset < encoded.size()) {
        const DWORD requested = static_cast<DWORD>((std::min)(
            encoded.size() - offset,
            static_cast<std::size_t>(MAXDWORD)));
        DWORD written = 0;
        if (!WriteFile(file, encoded.data() + offset, requested,
            &written, nullptr) || written == 0) {
            return;
        }
        offset += written;
    }
}

std::wstring InventoryPathSnapshot() {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    return g_inventory_path;
}

bool ReopenInventory(HANDLE* output) {
    const std::wstring path = InventoryPathSnapshot();
    if (!output || path.empty()) return false;
    if (*output != INVALID_HANDLE_VALUE) CloseHandle(*output);
    *output = CreateFileW(path.c_str(), FILE_APPEND_DATA,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    return *output != INVALID_HANDLE_VALUE;
}

std::vector<LoadedModuleInfo> EnumerateModules() {
    std::vector<LoadedModuleInfo> modules;
    std::vector<HMODULE> handles(256);
    for (;;) {
        DWORD needed = 0;
        if (!EnumProcessModulesEx(GetCurrentProcess(), handles.data(),
                static_cast<DWORD>(handles.size() * sizeof(HMODULE)),
                &needed, LIST_MODULES_ALL)) {
            return modules;
        }
        const std::size_t count = needed / sizeof(HMODULE);
        if (count <= handles.size()) {
            handles.resize(count);
            break;
        }
        handles.resize(count + 32);
    }
    modules.reserve(handles.size());
    for (HMODULE handle : handles) {
        LoadedModuleInfo info;
        info.path = ModulePath(handle);
        if (info.path.empty() || !HasTrackedExtension(info.path)) continue;
        info.name = BaseName(info.path);
        MODULEINFO module{};
        if (GetModuleInformation(GetCurrentProcess(), handle, &module,
                sizeof(module))) {
            info.base = reinterpret_cast<std::uintptr_t>(
                module.lpBaseOfDll);
            info.image_size = module.SizeOfImage;
        }
        modules.push_back(std::move(info));
    }
    std::sort(modules.begin(), modules.end(),
        [](const auto& left, const auto& right) {
            const int order = _wcsicmp(
                left.name.c_str(), right.name.c_str());
            if (order != 0) return order < 0;
            return _wcsicmp(left.path.c_str(), right.path.c_str()) < 0;
        });
    return modules;
}

std::wstring ReadGameVersion(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(
        path.c_str(), &ignored);
    if (size == 0) return L"unknown";
    std::vector<std::uint8_t> bytes(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, bytes.data())) {
        return L"unknown";
    }
    VS_FIXEDFILEINFO* info = nullptr;
    UINT info_size = 0;
    if (!VerQueryValueW(bytes.data(), L"\\",
            reinterpret_cast<void**>(&info), &info_size) ||
        !info || info_size < sizeof(*info)) {
        return L"unknown";
    }
    std::array<wchar_t, 64> text{};
    std::swprintf(text.data(), text.size(), L"%u.%u.%u.%u",
        HIWORD(info->dwFileVersionMS), LOWORD(info->dwFileVersionMS),
        HIWORD(info->dwFileVersionLS), LOWORD(info->dwFileVersionLS));
    return text.data();
}

std::wstring BuildInventoryPath(HMODULE self_module) {
    const std::wstring self = ModulePath(self_module);
    if (self.empty()) return {};
    std::filesystem::path path(self);
    path.replace_filename(L"CrimsonModMenu-modules-");
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    std::array<wchar_t, 48> suffix{};
    std::swprintf(suffix.data(), suffix.size(),
        L"%04u%02u%02u-%02u%02u%02u-%03uZ.log",
        utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute,
        utc.wSecond, utc.wMilliseconds);
    path += suffix.data();
    return path.wstring();
}

DWORD WINAPI InventoryWriter(void*) noexcept {
    try {
        HANDLE file = INVALID_HANDLE_VALUE;
        if (!ReopenInventory(&file)) {
            LogWarn("Module inventory writer could not open its log file");
            return 0;
        }
        std::vector<LoadedModuleEvent> batch;
        batch.reserve(kModuleEventsPerWrite);
        for (;;) {
            {
                std::unique_lock<std::mutex> lock(g_state_mutex);
                g_writer_wake.wait(lock, [] {
                    return !g_events.empty() ||
                        !g_accepting.load(std::memory_order_acquire);
                });
                if (g_events.empty() &&
                    !g_accepting.load(std::memory_order_acquire)) break;
                while (!g_events.empty() &&
                       batch.size() < kModuleEventsPerWrite) {
                    batch.push_back(std::move(g_events.front()));
                    g_events.pop_front();
                }
            }
            if (file == INVALID_HANDLE_VALUE &&
                !ReopenInventory(&file)) {
                batch.clear();
                continue;
            }
            // 名称与路径在分配成功后才写入，异常记录也必须安全跳过
            // Names and paths are written only after allocation succeeds, so exceptional records must also be skipped safely
            for (const LoadedModuleEvent& event : batch) {
                const std::wstring_view path(
                    event.path, event.path_length);
                WriteOne(file, L"[LoadedModule] timestamp=" +
                    UtcTimestamp() + L"; name=" +
                    SanitizeField(BaseName(path)) + L"; path=" +
                    (path.empty() ? L"unknown" :
                        SanitizeField(std::wstring(path))) + L"; kind=" +
                    ModuleKind(path) + L"; base=" + Hex(event.base) +
                    L"; image_size=" + Hex(event.image_size) +
                    L"; loader_flags=" + Hex(event.loader_flags) +
                    L"\r\n");
            }
            if (g_event_dropped.exchange(false, std::memory_order_acq_rel)) {
                WriteOne(file,
                    L"[ModuleInventoryEvent] dropped=true; "
                    L"reason=duplicate_queue_full_or_table_full\r\n");
            }
            FlushFileBuffers(file);
            g_queued_events.fetch_sub(
                static_cast<std::uint64_t>(batch.size()),
                std::memory_order_relaxed);
            batch.clear();
        }
        FlushFileBuffers(file);
        CloseHandle(file);
        return 0;
    } catch (...) {
        return 1;
    }
}

void NTAPI LoaderNotification(std::uint32_t reason,
                              const ModuleNotificationData* data,
                              void*) noexcept {
    if (!g_active.load(std::memory_order_acquire) || !data) return;
    if (reason == 1) {
        QueueModuleEvent(*data);
    } else if (reason == 2) {
        ForgetModuleFromNotification(*data);
    }
}

bool StartLoaderNotifications() {
    g_active.store(false, std::memory_order_release);
    const HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto subscribe = reinterpret_cast<RegisterLdrNotificationFn>(
        GetProcAddress(ntdll, "LdrRegisterDllNotification"));
    g_unregister_loader_notification =
        reinterpret_cast<UnregisterLdrNotificationFn>(
            GetProcAddress(ntdll, "LdrUnregisterDllNotification"));
    if (!subscribe || !g_unregister_loader_notification) return false;
    const LONG status = subscribe(0, &LoaderNotification, nullptr,
        &g_ldr_notification);
    if (status < 0 || !g_ldr_notification) {
        g_ldr_notification = nullptr;
        return false;
    }
    // 通知安装完成后才启用入队，避免回调在注册返回前访问未就绪的写线程
    // Enable queuing after installation, preventing callbacks from reaching a writer that is not ready before registration returns
    g_active.store(true, std::memory_order_release);
    return true;
}

void StopLoaderNotifications() {
    g_active.store(false, std::memory_order_release);
    // 与加载通知入口共用同一锁，阻止注销期间新的回调进入本模块
    // Use the same lock as the loader notification entry so no new callback enters this module during unregistration
    std::unique_lock<std::mutex> notification_lock(
        g_notification_mutex, std::defer_lock);
    while (!notification_lock.try_lock()) {
        Sleep(0);
    }
    if (g_ldr_notification && g_unregister_loader_notification) {
        g_unregister_loader_notification(g_ldr_notification);
    }
    g_ldr_notification = nullptr;
    // 注销等待进行中的通知完成，此后才允许释放其引用的模块状态
    // Unregistration waits for an in-flight notification, after which its module state may be released
}

} // 匿名命名空间结束
// End of the anonymous namespace

// 菜单注册完成且临时加载器已卸载后写入最终启动库存
// Write the final startup inventory after menu registration, once temporary loaders have unloaded
void WriteStartupSnapshot(const std::wstring& inventory_path) {
    const std::wstring game_path = ModulePath(nullptr);
    if (game_path.empty() || inventory_path.empty()) return;
    if (g_initialized.load(std::memory_order_acquire)) {
        // 同一会话只捕获一次启动库存，重复调用不会重复写入
        // Capture the startup inventory once per session; repeated calls do not append duplicates
        return;
    }
    // 先停用库存写入，确保启动快照与动态记录不交错
    // Disable inventory writes first so the startup snapshot and dynamic records never interleave
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_accepting.store(false, std::memory_order_release);
    }
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!event) return;
    HANDLE file = CreateFileW(inventory_path.c_str(), GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_DELETE,
        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        CloseHandle(event);
        return;
    }

    const std::wstring install =
        std::filesystem::path(game_path).parent_path().wstring();
    WriteOne(file,
        L"[Inventory] format=\"Crimson Mod Menu module inventory\"; version=1\r\n");
    WriteOne(file, L"[Game] install_path=" + SanitizeField(install) +
        L"; executable=" + SanitizeField(game_path) +
        L"; version=" + ReadGameVersion(game_path) +
        L"; PID=" + std::to_wstring(GetCurrentProcessId()) + L"\r\n");
    const auto modules = EnumerateModules();
    WriteOne(file, L"[LoadedModules] scope=current_game_process; "
        L"module_count=" + std::to_wstring(modules.size()) +
        L"; extensions=DLL,ASI,EXE\r\n");
    for (std::size_t index = 0; index < modules.size(); ++index) {
        const auto& module = modules[index];
        WriteOne(file, L"[LoadedModule] index=" +
            std::to_wstring(index) +
            L"; name=" + SanitizeField(module.name) +
            L"; path=" + SanitizeField(module.path) +
            L"; kind=" + ModuleKind(module.path) +
            L"; base=" + Hex(module.base) +
            L"; image_size=" + Hex(module.image_size) + L"\r\n");
    }
    FlushFileBuffers(file);
    const std::string host_version = CRIMSON_MOD_MENU_VERSION_STRING;
    WriteOne(file, L"[Host] name=CrimsonModMenu.asi; version=" +
        std::wstring(host_version.begin(), host_version.end()) + L"\r\n");
    FlushFileBuffers(file);

    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_inventory_path = inventory_path;
        g_events.clear();
    }
    g_event_dropped.store(false, std::memory_order_release);
    g_queued_events.store(0, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(g_known_mutex);
        g_known_module_paths.clear();
        for (const auto& module : modules) {
            g_known_module_paths.insert(WideLower(module.path));
        }
    }
    g_wake_event.store(event, std::memory_order_release);
    g_writer_thread = CreateThread(nullptr, 0, InventoryWriter, nullptr,
        0, nullptr);
    if (!g_writer_thread) {
        g_initialized.store(false, std::memory_order_release);
        g_accepting.store(false, std::memory_order_release);
        CloseHandle(file);
        CloseHandle(event);
        g_wake_event.store(nullptr, std::memory_order_release);
        return;
    }
    // 快照完成后才启用写线程，避免队列为空时线程提前退出
    // Enable the writer only after the snapshot so an empty queue cannot stop it early
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_accepting.store(true, std::memory_order_release);
        g_initialized.store(true, std::memory_order_release);
    }
    g_writer_wake.notify_all();
    const bool notifications_ready = StartLoaderNotifications();
    const std::string inventory_text = Utf8(inventory_path);
    LogInfo("Module inventory: path=%s; startup_modules=%zu; "
        "load_notifications=%s",
        inventory_text.c_str(), modules.size(),
        notifications_ready ? "enabled" : "unavailable");
}

void InitializeLoadedModuleLog(HMODULE self_module) {
    const std::wstring path = BuildInventoryPath(self_module);
    if (path.empty()) return;
    // 加载器初始化期间只建立会话路径，菜单注册完成后捕获最终库存
    // Establish the session path during loader initialization and capture the final inventory after menu registration
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_inventory_path = path;
    }
}

void CaptureLoadedModuleStartup() {
    const std::wstring path = InventoryPathSnapshot();
    if (!path.empty()) WriteStartupSnapshot(path);
}

void LoadedModuleBackgroundTick() {
    // 写线程自行监听唤醒事件，后台只补发可能丢失的信号
    // The writer owns its wake event, while the background only resends a potentially lost signal
    DrainLoadedModuleEvents();
}

bool IsLoadedModuleLogEnabled() noexcept {
    return g_active.load(std::memory_order_acquire);
}

void OnLoadedModuleNotification(std::uint32_t reason,
                                const void* notification_data) noexcept {
    LoaderNotification(reason,
        static_cast<const ModuleNotificationData*>(notification_data),
        nullptr);
}

void DrainLoadedModuleEvents() {
    if (HANDLE wake = g_wake_event.load(std::memory_order_acquire)) {
        SetEvent(wake);
    }
}

std::wstring GetLoadedModuleLogPath() {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    return g_inventory_path;
}

std::uint64_t LoadedModuleEventCount() noexcept {
    return g_queued_events.load(std::memory_order_acquire);
}

void BeginLoadedModuleLogShutdown() {
    g_accepting.store(false, std::memory_order_release);
    if (!g_initialized.load(std::memory_order_acquire)) return;
    StopLoaderNotifications();
    g_writer_wake.notify_all();
    if (HANDLE wake = g_wake_event.load(std::memory_order_acquire)) {
        SetEvent(wake);
    }
}

void ShutdownLoadedModuleLog() {
    BeginLoadedModuleLogShutdown();
    HANDLE thread = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        thread = g_writer_thread;
    }
    if (thread) {
        const DWORD result = WaitForSingleObject(thread, 5000);
        if (result != WAIT_OBJECT_0) {
            return;
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        if (thread && g_writer_thread == thread) {
            CloseHandle(g_writer_thread);
            g_writer_thread = nullptr;
        }
    }
    if (HANDLE wake = g_wake_event.exchange(nullptr,
            std::memory_order_acq_rel)) {
        CloseHandle(wake);
    }
    // 加载线程可能持有局部清单路径或已取出的事件句柄；短等待后再释放共享状态
    // Loader threads may hold a local inventory path or an extracted event handle; wait briefly before releasing shared state
    {
        std::lock_guard<std::mutex> lock(g_notification_mutex);
    }
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_events.clear();
        g_inventory_path.clear();
    }
    {
        std::lock_guard<std::mutex> lock(g_known_mutex);
        g_known_module_paths.clear();
    }
    g_active.store(false, std::memory_order_release);
    g_initialized.store(false, std::memory_order_release);
    g_accepting.store(false, std::memory_order_release);
    g_event_dropped.store(false, std::memory_order_release);
    g_queued_events.store(0, std::memory_order_release);
}

} // 命名空间 cmm 结束
// End of namespace cmm
