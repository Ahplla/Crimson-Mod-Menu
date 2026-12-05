#include "adapter.h"
#include "model.h"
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
        bool registered{}, force{};
        std::shared_ptr<const Model> model;
    };
    struct Action {
        Script* script{};
        std::string tab, key, text;
        std::uint64_t panel{}, widget{};
        std::uint32_t list_version{};
        CrimsonSettingValue value{};
        bool button{};
    };
    CrimsonModMenuApiV1 api{};
    std::atomic<bool> stopped{};
    std::map<std::string, std::unique_ptr<Script>> scripts;
    std::mutex queue_mutex;
    std::vector<Action> queue;
    std::atomic<unsigned> rejected{};

    static std::shared_ptr<const Model> Snapshot(Script& script) {
        return script.active.load() ? std::atomic_load(&script.model) : nullptr;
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
        auto model = Snapshot(script);
        if (!model || !tab || !key || script.owner->stopped.load()) return;
        const auto* row = Find(*model, tab, key);
        if (!row || row->item.read_only) return;
        Action action{&script, tab, key};
        action.panel = row->panel; action.widget = row->widget; action.button = !value;
        action.list_version = row->list_version;
        if (value) {
            if (value->type != row->item.current_value.type) return;
            action.value = *value;
            if (value->type == CRIMSON_VALUE_STRING) {
                if (!value->str_val || strnlen(value->str_val, 192) >= 192) return;
                action.text = value->str_val; action.value.str_val = nullptr;
            }
        } else if (row->item.control_type != CRIMSON_CONTROL_BUTTON) return;
        std::lock_guard lock(script.owner->queue_mutex);
        if (script.owner->queue.size() >= 256) { ++script.owner->rejected; return; }
        script.owner->queue.push_back(std::move(action));
    }
    static void Changed(const char* tab, const char* key, const CrimsonSettingValue* value, void* context) {
        try { if (value) Enqueue(*static_cast<Script*>(context), tab, key, value); } catch (...) {}
    }
    static void Button(const char* tab, const char* key, void* context) {
        try { Enqueue(*static_cast<Script*>(context), tab, key, nullptr); } catch (...) {}
    }
    void Report(Script& script, const char* text) {
        if (CRIMSON_API_HAS(api, log_mod_message)) api.log_mod_message(script.id.c_str(), CRIMSON_LOG_WARN, "BSX", text);
    }
    void Drain(const bsx_lua_ui_service_v5* ui, const bsx_lua_settings_service_v1* settings) {
        std::vector<Action> pending;
        { std::lock_guard lock(queue_mutex); pending.swap(queue); }
        for (const auto& action : pending) {
            auto& script = *action.script;
            auto model = Snapshot(script);
            if (!model) continue;
            const auto* row = Find(*model, action.tab, action.key);
            if (!row || row->panel != action.panel || row->widget != action.widget ||
                row->list_version != action.list_version) continue;
            bool accepted = false;
            if (row->ini && settings && settings->set_entry) {
                accepted = settings->set_entry(settings->context, script.folder.c_str(), row->section.c_str(),
                                               row->ini_key.c_str(), action.text.c_str()) == BSX_OK;
            } else if (ui && ui->submit_action) {
                const auto& value = action.value;
                float rgba[4]{};
                if (value.type == CRIMSON_VALUE_COLOR) {
                    rgba[0] = value.color_val.r / 255.f; rgba[1] = value.color_val.g / 255.f;
                    rgba[2] = value.color_val.b / 255.f; rgba[3] = value.color_val.a / 255.f;
                }
                accepted = ui->submit_action(ui->context, row->panel, row->widget, row->kind,
                    value.type == CRIMSON_VALUE_BOOL ? value.bool_val : 0,
                    value.type == CRIMSON_VALUE_FLOAT ? value.float_val : 0,
                    value.type == CRIMSON_VALUE_INT ? value.int_val : 0,
                    value.type == CRIMSON_VALUE_STRING ? action.text.c_str() : nullptr, rgba) != 0;
            }
            script.force = true;
            if (!accepted) Report(script, "Action was refused or the provider is unavailable; restoring the published value.");
        }
        if (rejected.exchange(0)) for (auto& [_, script] : scripts) if (script->registered) {
            script->force = true;
            Report(*script, "Action queue is full; try the control again.");
        }
    }
    void Publish(const std::string& folder, std::shared_ptr<Model> model) {
        auto found = scripts.find(folder);
        if (found == scripts.end()) {
            if (scripts.size() >= 512) return;
            auto script = std::make_unique<Script>(); script->owner = this;
            script->folder = folder; script->id = "bsx_" + Identity(folder);
            found = scripts.emplace(folder, std::move(script)).first;
        }
        auto& script = *found->second;
        const auto old = std::atomic_load(&script.model);
        if (script.registered && old && old->revision == model->revision && !script.force) return;
        model->Bind();
        std::atomic_store(&script.model, std::shared_ptr<const Model>(model));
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
        }
        if (!sameTabs) api.refresh(script.id.c_str(), nullptr, CRIMSON_REFRESH_MOD);
        script.force = false;
    }
    void Poll(Adapter::Lookup lookup) {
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
        stopped = true;
        for (auto& [_, script] : scripts) {
            script->active = false;
            if (script->registered) api.unregister_mod(script->id.c_str());
            script->registered = false;
        }
        std::lock_guard lock(queue_mutex); queue.clear();
    }
};
Adapter::Adapter(const CrimsonModMenuApiV1& api) : impl_(new Impl) { impl_->api = api; }
// 注册回调可能已被宿主快照借用，停止后保留小型上下文至进程退出。
// The host may already have borrowed callback contexts; retain these small contexts until process exit after stopping.
Adapter::~Adapter() { Stop(); }
void Adapter::Poll(Lookup lookup) { impl_->Poll(lookup); }
void Adapter::Stop() { impl_->Stop(); }
}
