#include "adapter.h"
#include "model.h"
#include <algorithm>
#include <atomic>
#include <array>
#include <map>
#include <mutex>
#include <unordered_map>

namespace cmm::bsx_lua {
namespace {
template<class T> const T* Service(Adapter::Lookup lookup, const char* name, std::uint32_t version) {
    const auto* p = lookup ? static_cast<const T*>(lookup(name)) : nullptr;
    return p && p->struct_size >= sizeof(T) && p->api_version == version ? p : nullptr;
}
thread_local std::shared_ptr<const Model> callback_model;
}
struct Adapter::Impl {
    struct Script {
        Impl* owner{};
        std::string folder, id;
        std::atomic<bool> active{};
        bool registered{}, force{}, radial_policy_dirty{};
        std::atomic<bool> queue_full{};
        std::atomic<std::shared_ptr<const Model>> model;
    };
    struct Action {
        Script* script{};
        std::string tab, key, text;
        std::uint64_t panel{}, widget{};
        std::uint32_t list_version{};
        CrimsonSettingValue value{};
        bool button{};
        std::int32_t option_offset{};
        std::string option_label;
    };
    CrimsonModMenuApiV1 api{};
    std::atomic<bool> stopped{};
    std::map<std::string, std::unique_ptr<Script>> scripts;
    std::mutex poll_mutex;
    std::mutex publish_mutex;
    std::mutex set_mutex;
    std::mutex action_mutex;
    std::vector<Action> action_queue;

    static std::shared_ptr<const Model> Snapshot(Script& script) {
        return script.active.load() ? script.model.load() : nullptr;
    }
    static int Info(const char*, CrimsonModInfo* out, void* context) {
        callback_model = Snapshot(*static_cast<Script*>(context));
        if (!out || !callback_model) return 0;
        *out = {callback_model->name.c_str(), "BSX Lua settings"}; return 1;
    }
    static int Tabs(const char*, CrimsonModTabList* out, void* context) {
        callback_model = Snapshot(*static_cast<Script*>(context));
        if (!out || !callback_model) return 0;
        *out = {callback_model->tabs.data(), static_cast<std::uint32_t>(callback_model->tabs.size())}; return 1;
    }
    static int Content(const char* key, const char*, CrimsonModTabContent* out, void* context) {
        callback_model = Snapshot(*static_cast<Script*>(context));
        if (!out || !key || !callback_model) return 0;
        for (const auto& page : callback_model->pages) if (page->key == key) {
            *out = {&page->section, 1}; return 1;
        }
        return 0;
    }
    static const Row* Find(const Model& model, const std::string& tab, const std::string& key) {
        for (const auto& page : model.pages) if (page->key == tab)
            for (const auto& row : page->rows) if (row.key == key) return &row;
        return nullptr;
    }
    static void Enqueue(Script& script, const char* tab, const char* key, const CrimsonSettingValue* value) {
        if (!script.active.load() || script.owner->stopped.load()) return;
        auto model = Snapshot(script);
        if (!model || !tab || !key || script.owner->stopped.load()) return;
        const auto* row = Find(*model, tab, key);
        if (!row || row->item.read_only) return;
        // 先取得动作锁，让已排队状态与合并操作保持一致。
        // Take the action lock first so queued state and coalescing remain consistent.
        std::lock_guard action_lock(script.owner->action_mutex);
        Action action{&script, tab, key};
        action.panel = row->panel; action.widget = row->widget; action.button = !value;
        action.list_version = row->list_version;
        if (value) {
            if (value->type != row->item.current_value.type) return;
            if (row->item.control_type == CRIMSON_CONTROL_DROPDOWN) {
                const auto count = static_cast<std::int32_t>(row->labels.size());
                if (value->int_val < 0 || value->int_val >= count) return;
                // 下一个快照可能添加或移除开头的 "None" 选项。
                // The next snapshot may add or remove the leading "None" option.
                action.option_offset = row->option_offset;
                action.option_label = row->labels[value->int_val];
            }
            action.value = *value;
            if (value->type == CRIMSON_VALUE_STRING) {
                if (!value->str_val || strnlen(value->str_val, 192) >= 192) return;
                action.text = value->str_val;
                action.value.str_val = nullptr;
            }
        } else if (row->item.control_type != CRIMSON_CONTROL_BUTTON) return;
        // 仅合并相邻的相同设置，不跨过按钮或其他设置。
        // Coalesce adjacent edits only. Every button is an ordering boundary.
        auto& pending = script.owner->action_queue;
        if (!action.button && !pending.empty()) {
            auto& last = pending.back();
            if (!last.button && last.script == &script && last.tab == tab && last.key == key &&
                last.panel == action.panel && last.widget == action.widget && last.list_version == action.list_version) {
                last = std::move(action);
                return;
            }
        }
        if (pending.size() >= 256) {
            script.queue_full = true;
            return;
        }
        pending.push_back(std::move(action));
    }
    static void Changed(const char* tab, const char* key, const CrimsonSettingValue* value, void* context) {
        auto* script = static_cast<Script*>(context);
        try {
            // 宿主在 on_button_clicked 后发送 NONE，仅由按钮回调将点击加入队列。
            // The host sends NONE after on_button_clicked. Only the button callback queues a click.
            if (script && value && value->type != CRIMSON_VALUE_NONE)
                Enqueue(*script, tab, key, value);
        } catch (...) {}
    }
    static void Button(const char* tab, const char* key, void* context) {
        try { Enqueue(*static_cast<Script*>(context), tab, key, nullptr); } catch (...) {}
    }
    void Report(Script& script, const char* text) {
        if (CRIMSON_API_HAS(api, log_mod_message)) api.log_mod_message(script.id.c_str(), CRIMSON_LOG_WARN, "BSX", text);
    }
    void Drain(const bsx_lua_ui_service_v5* ui, const bsx_lua_settings_service_v1* settings) {
        std::vector<Action> pending;
        {
            // 在设置队列锁内快照，防止新值插入已取出的旧动作之间。
            // Snapshot the queued actions under the settings lock so a new value cannot interleave with an older one.
            std::lock_guard set_lock(set_mutex);
            std::lock_guard action_lock(action_mutex);
            pending.swap(action_queue);
        }
        for (const auto& action : pending) {
            auto& script = *action.script;
            auto model = Snapshot(script);
            if (!model) continue;
            const auto* row = Find(*model, action.tab, action.key);
            if (!row || row->panel != action.panel || row->widget != action.widget ||
                row->list_version != action.list_version || row->item.read_only ||
                (!action.button && row->item.current_value.type != action.value.type)) continue;
            bool accepted = false;
            if (row->ini && settings && settings->set_entry) {
                std::lock_guard set_lock(set_mutex);
                if (!stopped.load() && script.active.load())
                    accepted = settings->set_entry(settings->context, script.folder.c_str(), row->section.c_str(),
                                                   row->ini_key.c_str(), action.text.c_str()) == BSX_OK;
            } else if (ui && ui->submit_action) {
                const auto& value = action.value;
                float rgba[4]{};
                if (value.type == CRIMSON_VALUE_COLOR) {
                    rgba[0] = value.color_val.r / 255.f; rgba[1] = value.color_val.g / 255.f;
                    rgba[2] = value.color_val.b / 255.f; rgba[3] = value.color_val.a / 255.f;
                }
                if (!stopped.load() && script.active.load()) {
                    std::int32_t submittedInt = value.type == CRIMSON_VALUE_INT ? value.int_val : 0;
                    if (row->item.control_type == CRIMSON_CONTROL_DROPDOWN) {
                        submittedInt -= action.option_offset;
                        const auto displayed = submittedInt + row->option_offset;
                        if (submittedInt >= 0 && (static_cast<std::size_t>(displayed) >= row->labels.size() ||
                            row->labels[displayed] != action.option_label)) continue;
                    }
                    accepted = ui->submit_action(ui->context, row->panel, row->widget, row->kind,
                        value.type == CRIMSON_VALUE_BOOL ? value.bool_val : 0,
                        value.type == CRIMSON_VALUE_FLOAT ? value.float_val : 0,
                        submittedInt,
                        value.type == CRIMSON_VALUE_STRING ? action.text.c_str() : nullptr, rgba) != 0;
                }
            }
            if (!accepted) Report(script, "Action was refused or the provider is unavailable; restoring the published value.");
            // 下一次轮询时重建，因为读取方可能已看到当前模型。
            // Rebuild on the next poll because readers may already see the current model.
            if (!stopped.load() && script.active.load()) script.force = true;
        }
        for (auto& [_, script] : scripts) {
            if (script->queue_full.exchange(false) && script->active.load()) {
                script->force = true;
                Report(*script, "Action queue full. Refreshing controls from the provider.");
            }
        }
    }

    std::shared_ptr<const Model> Published(Script& script) {
        // 轮询和立即回包的 BSX 实现可能在菜单回调线程更新模型。
        // A polling implementation and a loopback BSX implementation may publish from the menu callback thread.
        std::lock_guard publish_lock(publish_mutex);
        return Snapshot(script);
    }
    void Publish(const std::string& folder, std::shared_ptr<Model> model) {
        std::lock_guard publish_lock(publish_mutex);
        if (stopped.load()) return;
        auto found = scripts.find(folder);
        if (found == scripts.end()) {
            if (scripts.size() >= 512) return;
            auto script = std::make_unique<Script>(); script->owner = this;
            script->folder = folder; script->id = "bsx_" + Identity(folder);
            found = scripts.emplace(folder, std::move(script)).first;
        }
        auto& script = *found->second;
        const auto old = Snapshot(script);
        if (!old || old->revision != model->revision) script.radial_policy_dirty = true;
        if (script.registered && old && old->revision == model->revision && !script.force) return;
        // 仍属于同一已发布面板的值只用于局部重置，不能覆盖已排队的新值。
        // Values from the same published panel only restore failed edits and cannot overwrite a newer queued value.
        if (old && old->revision == model->revision) {
            std::lock_guard action_lock(action_mutex);
            for (const auto& action : action_queue) {
                if (action.script != &script || action.button) continue;
                auto* current = const_cast<Row*>(Find(*model, action.tab, action.key));
                if (!current || current->panel != action.panel || current->widget != action.widget ||
                    current->list_version != action.list_version) continue;
                current->item.current_value = action.value;
                if (action.value.type == CRIMSON_VALUE_STRING)
                    current->text = action.text;
            }
        }
        model->Bind();
        script.model.store(std::shared_ptr<const Model>(model));
        script.active = true;
        if (!script.registered) {
            CrimsonModRegistration registration{};
            registration.abi_version = CRIMSON_MOD_SETTINGS_ABI_VERSION; registration.struct_size = sizeof(registration);
            registration.mod_id = script.id.c_str(); registration.fallback_name = model->name.c_str();
            registration.mod_version = model->version.c_str(); registration.mod_author = "BSX Lua";
            registration.user_data = &script; registration.get_mod_info = Info; registration.get_tabs = Tabs;
            registration.get_tab_content = Content; registration.on_setting_changed = Changed;
            registration.on_button_clicked = Button;
            script.registered = api.register_mod(&registration) != 0;
            if (!script.registered) { script.active = false; return; }
        }
        bool sameTabs = old && old->pages.size() == model->pages.size();
        if (sameTabs) for (std::size_t i = 0; i < old->pages.size(); ++i)
            sameTabs = sameTabs && old->pages[i]->key == model->pages[i]->key && old->pages[i]->title == model->pages[i]->title;
        for (const auto& page : model->pages) {
            // BSX 负责持久化，不让宿主生成另一份 INI 或推断保存、默认值语义。
            // BSX owns persistence; the host must not create another INI or infer save and default semantics.
            if (!sameTabs) api.set_tab_managed(script.id.c_str(), page->key.c_str(), 1);
            CrimsonModTabContent content{&page->section, 1};
            if (sameTabs) api.update_tab_content(script.id.c_str(), page->key.c_str(), &content);
            // 菜单和轮盘可使用同一设置控件；文本、热键与只读状态仅在菜单中提供。
            // The menu and wheel share configurable controls; text, hotkeys and read-only status remain menu only.
            if (CRIMSON_API_HAS(api, set_item_radial) && (!sameTabs || script.radial_policy_dirty)) {
                for (const auto& row : page->rows) {
                    if (!row.item.key) continue;
                    if (api.set_item_radial(script.id.c_str(), page->key.c_str(), row.key.c_str(),
                        row.radial_hide ? CRIMSON_RADIAL_HIDE : CRIMSON_RADIAL_DEFAULT) == 0) {
                        Report(script, "The radial control policy could not be applied.");
                    }
                }
            }
        }
        script.radial_policy_dirty = false;
        if (!sameTabs) api.refresh(script.id.c_str(), nullptr, CRIMSON_REFRESH_MOD);
        script.force = false;
    }
    void Poll(Adapter::Lookup lookup) {
        std::lock_guard poll_lock(poll_mutex);
        if (stopped) return;
        auto* ui = Service<bsx_lua_ui_service_v5>(lookup, BSX_LUA_UI_SERVICE_V5, 5);
        auto* settings = Service<bsx_lua_settings_service_v1>(lookup, BSX_LUA_SETTINGS_SERVICE, 1);
        auto* status = Service<bsx_status_service_v1>(lookup, "BSX.Status/1", 1);
        if (ui && (!ui->snapshot || !ui->submit_action || !ui->copy_list_items)) ui = nullptr;
        if (settings && (!settings->list_entries || !settings->set_entry)) settings = nullptr;
        std::map<std::string, std::shared_ptr<Model>> models;
        if (status && status->count && status->at) {
            const auto count = std::min(status->count(), 512u);
            for (std::uint32_t i = 0; i < count; ++i) {
                bsx_status_row_v1 row{};
                if (status->at(i, &row) != BSX_OK || row.state != BSX_PLUGIN_LOADED) continue;
                std::string file(row.file, strnlen(row.file, sizeof(row.file)));
                if (!file.starts_with("scripts/") || file.size() <= 8 || file.size() >= sizeof(row.file) - 1) continue;
                auto model = std::make_shared<Model>();
                model->name.assign(row.name, strnlen(row.name, sizeof(row.name)));
                model->version.assign(row.version, strnlen(row.version, sizeof(row.version)));
                model->revision = Hash(row.name, sizeof(row.name));
                models.emplace(file.substr(8), std::move(model));
            }
        }
        if (ui) {
            const auto capacity = std::min<std::size_t>(ui->snapshot(ui->context, nullptr, 0), BSX_LUA_UI_V5_MAX_PANELS);
            // 面板约 72 KiB，必须在堆上分配并限制总量。
            // Each panel is about 72 KiB; allocate on the heap and cap the total.
            std::vector<bsx_lua_ui_panel_v5> panels(capacity);
            const auto count = std::min(capacity, ui->snapshot(ui->context, panels.data(), capacity));
            std::unordered_map<std::string, unsigned> duplicates;
            for (std::size_t i = 0; i < count; ++i) {
                const auto& panel = panels[i];
                const std::string folder(panel.owner, strnlen(panel.owner, sizeof(panel.owner)));
                if (folder.empty() || folder.size() >= sizeof(panel.owner) - 1 || IsHud(panel)) continue;
                auto& model = models[folder];
                if (!model) { model = std::make_shared<Model>(); model->name = folder; }
                std::string identity = folder + "\n" + std::string(panel.title, strnlen(panel.title, sizeof(panel.title)));
                model->pages.push_back(ConvertPanel(panel, *ui, duplicates[identity]++, model->revision));
            }
        }
        for (auto& [folder, model] : models) {
            if (model->pages.empty() && settings) {
                auto page = ConvertSettings(folder, *settings, model->revision);
                if (!page->rows.empty()) model->pages.push_back(std::move(page));
            }
            if (!model->pages.empty()) Publish(folder, model);
        }
        for (auto& [folder, script] : scripts) {
            const auto it = models.find(folder);
            if (script->registered && (it == models.end() || it->second->pages.empty())) {
                script->active = false; api.unregister_mod(script->id.c_str()); script->registered = false;
            }
        }
        // 先更新实例身份，再处理复制的动作，防止旧控件动作击中新脚本实例。
        // Refresh instance identities before draining copied actions so stale controls cannot act on a new script instance.
        Drain(ui, settings);
    }

    void Stop() {
        std::lock_guard poll_lock(poll_mutex);
        {
            std::lock_guard publish_lock(publish_mutex);
            if (stopped.exchange(true)) return;
        }
        for (auto& [_, script] : scripts) {
            script->active = false;
            script->queue_full = false;
            if (script->registered) api.unregister_mod(script->id.c_str());
            script->registered = false;
        }
        {
            // 清理排队动作时先取得设置锁，避免与正在执行的 INI 写入交错。
            // Take the settings lock before clearing actions so teardown cannot interleave with an INI write.
            std::lock_guard set_lock(set_mutex);
            std::lock_guard action_lock(action_mutex);
            action_queue.clear();
        }
    }
};
Adapter::Adapter(const CrimsonModMenuApiV1& api) : impl_(new Impl) { impl_->api = api; }
// 注册回调可能已被宿主快照借用，停止后保留小型上下文至进程退出。
// The host may already have borrowed callback contexts; retain these small contexts until process exit after stopping.
Adapter::~Adapter() { Stop(); }
void Adapter::Poll(Lookup lookup) { impl_->Poll(lookup); }
void Adapter::Stop() { impl_->Stop(); }
}
