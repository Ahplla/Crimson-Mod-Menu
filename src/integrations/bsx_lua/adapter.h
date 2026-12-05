#pragma once
#include "crimson_mod_menu_api.h"
#include <memory>

namespace cmm::bsx_lua {
// 适配器仅通过公开函数表接入菜单；服务查询可以由真实运行库或测试宿主提供。
// The adapter uses only the public menu table; service lookup comes from the runtime or a test host.
class Adapter {
public:
    using Lookup = void* (*)(const char*);
    explicit Adapter(const CrimsonModMenuApiV1& api);
    ~Adapter();
    Adapter(const Adapter&) = delete;
    Adapter& operator=(const Adapter&) = delete;
    void Poll(Lookup lookup);
    void Stop();
private:
    struct Impl;
    Impl* impl_;
};
void Start();
void Stop();
}
