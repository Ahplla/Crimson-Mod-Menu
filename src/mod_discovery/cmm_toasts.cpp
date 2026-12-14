#include "cmm_registry.h"
#include "core/cmm_config.h"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <limits>

namespace cmm {
namespace {
bool CopyToastText(const char* source, size_t limit, bool required, std::string& out) {
    if (!source) return !required;
    const auto length = strnlen(source, limit + 1);
    if (length > limit || (required && !length)) return false;
    if (length && !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, source, static_cast<int>(length), nullptr, 0)) return false;
    out.assign(source, length);
    return std::none_of(out.begin(), out.end(), [](unsigned char c) { return c < 32 && c != '\n' && c != '\r' && c != '\t'; });
}
std::shared_ptr<ToastRequest> MakeToast(const std::string& mod_id, const CrimsonToast* source) {
    // 旧版 40 字节结构继续可用，副标题只在扩展大小下读取。
    // The previous 40-byte structure stays valid; the subtitle is read only with the extended size.
    if (!source || (source->struct_size != sizeof(CrimsonToast) && source->struct_size != CRIMSON_TOAST_BYTES_V1)) return {};
    const bool extended = source->struct_size == sizeof(CrimsonToast);
    CrimsonToast value{};
    std::memcpy(&value, source, extended ? sizeof(value) : CRIMSON_TOAST_BYTES_V1);
    if (value.style > CRIMSON_TOAST_EVENT || value.reserved || !value.duration_ms || value.duration_ms > 60000 ||
        value.fade_in_ms > 60000 || value.fade_out_ms > 60000) return {};
    auto request = std::make_shared<ToastRequest>();
    if (!CopyToastText(value.title, CRIMSON_TOAST_MAX_TITLE_BYTES, false, request->title) ||
        !CopyToastText(extended ? value.subtitle : nullptr, CRIMSON_TOAST_MAX_SUBTITLE_BYTES, false, request->subtitle) ||
        !CopyToastText(value.message, CRIMSON_TOAST_MAX_TEXT_BYTES, true, request->message)) return {};
    if (request->title.find_first_of("\r\n\t") != std::string::npos ||
        request->subtitle.find_first_of("\r\n\t") != std::string::npos ||
        (value.style == CRIMSON_TOAST_SHORT &&
         (!request->title.empty() || !request->subtitle.empty() || request->message.find_first_of("\r\n\t") != std::string::npos))) return {};
    request->mod_id = mod_id;
    request->style = value.style;
    request->duration_ms = value.duration_ms;
    request->fade_in_ms = value.fade_in_ms;
    request->fade_out_ms = value.fade_out_ms;
    return request;
}
}

CrimsonToastHandle ModRegistry::ShowToast(const std::string& mod_id, const CrimsonToast* source) {
    auto request=MakeToast(mod_id,source);
    if (!request) return 0;
    std::lock_guard lock(m_mutex);
    if (!HostConfigStore::Instance().ToastsEnabled() || std::none_of(m_mods.begin(), m_mods.end(), [&](const auto& mod) { return mod.mod_id == mod_id; }) ||
        m_nextToastHandle == std::numeric_limits<CrimsonToastHandle>::max()) return 0;
    // 覆盖模式：新通知立即替换当前正在显示或待显示的通知，避免多条通知排队阻塞。
    // Overwrite mode: replace any active or pending toast immediately so new notifications never queue behind old ones.
    RemoveToastsLocked(nullptr);
    m_startedToast = 0;
    m_toastDismissing = false;
    request->handle = ++m_nextToastHandle;
    m_toasts.push_back(request);
    return request->handle;
}

bool ModRegistry::UpdateToast(const std::string& mod_id, CrimsonToastHandle handle, const CrimsonToast* source) {
    auto replacement=MakeToast(mod_id,source);
    if (!replacement || !handle) return false;
    std::lock_guard lock(m_mutex);
    if (!HostConfigStore::Instance().ToastsEnabled()) return false;
    const auto it=std::find_if(m_toasts.begin(),m_toasts.end(),[&](const auto& t) { return t->mod_id==mod_id && t->handle==handle; });
    if (it==m_toasts.end() || (*it)->dismiss_requested) return false;
    replacement->handle=handle;
    (*it)->cancelled.store(true,std::memory_order_release);
    *it=std::move(replacement);
    if (m_startedToast==handle) m_startedToast=0;
    return true;
}

bool ModRegistry::DismissToast(const std::string& mod_id, CrimsonToastHandle handle) {
    std::lock_guard lock(m_mutex);
    const auto it=std::find_if(m_toasts.begin(),m_toasts.end(),[&](const auto& t) { return t->mod_id==mod_id && t->handle==handle; });
    if (it==m_toasts.end()) return false;
    if (m_startedToast==handle) (*it)->dismiss_requested=true;
    else {
        (*it)->cancelled.store(true,std::memory_order_release);
        m_toasts.erase(it);
    }
    return true;
}

void ModRegistry::ClearToasts() {
    std::lock_guard lock(m_mutex);
    RemoveToastsLocked(nullptr);
}

bool ModRegistry::CancelToast(const std::string& mod_id, CrimsonToastHandle handle) {
    std::lock_guard lock(m_mutex);
    const auto it = std::find_if(m_toasts.begin(), m_toasts.end(), [&](const auto& t) { return t->mod_id == mod_id && t->handle == handle; });
    if (it == m_toasts.end()) return false;
    (*it)->cancelled.store(true, std::memory_order_release);
    m_toasts.erase(it);
    return true;
}

// 与注册表锁使用相同的锁序，注销与提交不能交错留下旧代请求。
// Use the registry's lock order so unregistering cannot interleave with submission and leave old-generation requests.
void ModRegistry::RemoveToastsLocked(const std::string* mod_id) {
    std::erase_if(m_toasts, [&](const auto& t) {
        if (mod_id && t->mod_id != *mod_id) return false;
        t->cancelled.store(true, std::memory_order_release);
        return true;
    });
}

bool ModRegistry::HasToastWork() const {
    std::lock_guard lock(m_mutex);
    return !m_toasts.empty();
}

ToastFrame ModRegistry::GetToastFrame(uint64_t now) {
    std::lock_guard lock(m_mutex);
    if (!HostConfigStore::Instance().ToastsEnabled()) { RemoveToastsLocked(nullptr); return {}; }
    while (!m_toasts.empty()) {
        const auto& t = m_toasts.front();
        if (m_startedToast != t->handle) {
            m_startedToast = t->handle;
            m_toastStartedAt = now;
            m_toastDismissing = false;
        }
        const auto elapsed = now >= m_toastStartedAt ? now - m_toastStartedAt : 0;
        if (t->dismiss_requested) {
            if (!m_toastDismissing) {
                m_toastDismissing=true;
                m_toastDismissedAt=now;
                m_toastDismissElapsed=elapsed;
            }
            const auto leaving=now>=m_toastDismissedAt ? now-m_toastDismissedAt : 0;
            if (t->fade_out_ms && leaving<t->fade_out_ms)
                return {t,m_toastDismissElapsed,1-float(leaving)/t->fade_out_ms};
        } else if (elapsed < uint64_t(t->fade_in_ms) + t->duration_ms + t->fade_out_ms) return {t, elapsed};
        m_toasts.pop_front();
    }
    m_startedToast = 0;
    return {};
}
}
