# Integration Templates

Fill in [OPTION_MAP.md](OPTION_MAP.md) before wiring code.

1. Connection.hpp: Safe CrimsonModMenu_GetApi negotiation, zero initialization, and automatic validation of every advertised function slot up to struct_size based on the target SDK's CrimsonModMenuApiV1 layout.
2. IniToggle.hpp: Localized tab, section, toggle item, value validation, reset, and by value save callback for a mod owned INI.

## Quick Connect Pattern (Mod Owned INI)

Load and validate your existing INI before registering, then connect outside DllMain:

```cpp
const HMODULE host = GetModuleHandleW(L"CrimsonModMenu.asi");
if (cmm::integration::Connect(host, api) == cmm::integration::ConnectResult::Ready) {
    const auto reg = settings.Registration(mod_id, display_name, mod_version, mod_author);
    registered = api.register_mod(&reg) == 1;
}
```

1. Check optional API members with CRIMSON_API_HAS before calling them.
2. Stop new calls and remove listeners. Call unregister_mod outside callbacks and DllMain. If it fails, keep state alive and retry. Release state only after success and callback completion.
3. For host managed persistence instead of a mod owned INI, prefer crimson::App::EnablePersistence (or Mod::EnableHostPersistence & Mod::GetStoredValue) before registration.
