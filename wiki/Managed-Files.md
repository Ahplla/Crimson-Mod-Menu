# Managed Files

Modules may keep their own files beside their settings. Every registered module owns one folder inside the CrimsonModMenu folder, which sits in the game's Bin64 folder next to CrimsonModMenu.asi. That folder holds the module's stored settings, its managed logs, and any data files the module creates.

| Item | Location |
| --- | --- |
| Module folder | Bin64\CrimsonModMenu\<mod_id> |
| Stored settings | Bin64\CrimsonModMenu\<mod_id>\<mod_id>.ini |
| Managed logs | Bin64\CrimsonModMenu\<mod_id>\<mod_id>-YYYYMMDD-HHMMSS-mmm.log |
| Module files | Bin64\CrimsonModMenu\<mod_id>\<any>.* |

Relative paths are the only accepted form. Absolute paths, drive letters and parent segments are rejected, so a module stays strictly inside its own folder. Nested relative paths such as data\catalog.json create intermediate folders automatically.

## The host itself

Crimson Mod Menu uses the same layout under Bin64\CrimsonModMenu\CrimsonModMenu for CrimsonModMenu.ini, session logs, and crash reports.

## Directory queries & whole-file helpers

get_mod_data_dir returns the module folder in UTF-8 and creates it when missing. get_mod_file_path resolves a relative path inside that folder. In C++, App and Mod provide ReadModFile, WriteModFile, FileExists, RemoveModFile, CopyModFile, and ImportLegacyFile on top of atomic temp-file replacement.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Atomically save and reload a module-scoped JSON or text file with App helpers.
void SaveAndReadModPayload(crimson::App& app) {
    app.WriteModFile("data/presets.json", "{\"preset\":\"default\"}\n");

    std::string loaded;
    if (app.FileExists("data/presets.json") && app.ReadModFile("data/presets.json", loaded)) {
        app.LogInfo("Loaded presets.json from managed folder.");
    }
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
void SaveAndReadModPayloadLegacy(crimson::Mod& mod) {
    mod.WriteModFile("data/presets.json", "{\"preset\":\"default\"}\n");
    std::string loaded;
    mod.ReadModFile("data/presets.json", loaded);
}
```

#### C API

```c
void QueryModFolderC(const CrimsonModMenuApiV1* api, char* path_buf, uint32_t cap) {
    if (!api || !CRIMSON_API_HAS(*api, get_mod_file_path)) return;
    api->get_mod_file_path("example_mod", "data/presets.json", path_buf, cap);
}
```

<!-- sdk-tabs:end -->

## Streaming access & atomic replacement

file_open accepts CRIMSON_FILE_READ, CRIMSON_FILE_WRITE, CRIMSON_FILE_APPEND, CRIMSON_FILE_CREATE and CRIMSON_FILE_TRUNCATE, returning a handle or zero on error. crimson::ManagedFile wraps file handles with RAII closing on scope exit.

| Operation | Behaviour |
| --- | --- |
| file_read | Reads up to the requested byte count, returns count read or -1 |
| file_write | Writes up to the requested byte count, returns count written or -1 |
| file_seek | Moves position using a 64-bit offset and standard origin |
| file_size | Returns total size in bytes, or -1 |
| file_flush | Forces buffered content to disk, returns 1 on success |
| file_close | Releases handle; safe to call with null |

Write new content to a temporary relative path, close the handle, and call file_replace to swap atomically onto the final name so a crash never leaves a half-written file.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Stream a large payload via RAII ManagedFile, close before replacing, and swap atomically.
bool WriteLargeBinarySafe(crimson::App& app, const void* bytes, uint32_t size) {
    {
        crimson::ManagedFile temp(
            app.Client(),
            "example_mod",
            "data/cache.tmp",
            CRIMSON_FILE_WRITE | CRIMSON_FILE_CREATE | CRIMSON_FILE_TRUNCATE);
        if (!temp) return false;
        if (temp.Write(bytes, size) != static_cast<int64_t>(size) || !temp.Flush()) {
            return false;
        }
    } // Destructor closes temp handle before replacement on Windows
    return CRIMSON_API_HAS(app.Client().Api(), file_replace) &&
           app.Client().Api().file_replace("example_mod", "data/cache.tmp", "data/cache.bin") != 0;
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
bool WriteLargeBinaryLegacy(crimson::Client& client, const void* bytes, uint32_t size) {
    const auto& api = client.Api();
    if (!CRIMSON_API_HAS(api, file_open) || !CRIMSON_API_HAS(api, file_replace)) return false;
    CrimsonFileHandle h = api.file_open("example_mod", "data/cache.tmp",
                                        CRIMSON_FILE_WRITE | CRIMSON_FILE_CREATE | CRIMSON_FILE_TRUNCATE);
    if (!h) return false;
    const int64_t written = api.file_write(h, bytes, size);
    api.file_flush(h);
    api.file_close(h);
    if (written != static_cast<int64_t>(size)) return false;
    return api.file_replace("example_mod", "data/cache.tmp", "data/cache.bin") != 0;
}
```

#### C API

```c
int WriteLargeBinaryC(const CrimsonModMenuApiV1* api, const void* bytes, uint32_t size) {
    if (!api || !CRIMSON_API_HAS(*api, file_open) || !CRIMSON_API_HAS(*api, file_replace)) return 0;
    CrimsonFileHandle h = api->file_open("example_mod", "data/cache.tmp",
                                         CRIMSON_FILE_WRITE | CRIMSON_FILE_CREATE | CRIMSON_FILE_TRUNCATE);
    if (!h) return 0;
    int64_t written = api->file_write(h, bytes, size);
    api->file_flush(h);
    api->file_close(h);
    if (written != (int64_t)size) return 0;
    return api->file_replace("example_mod", "data/cache.tmp", "data/cache.bin") != 0;
}
```

<!-- sdk-tabs:end -->

## INI document helper

crimson::IniDocument provides RAII parsing, comment-preserving key updates, and serialization backed by the host ini_parse, ini_get, ini_set, ini_append, ini_copy_text, and ini_release functions.

<!-- sdk-tabs:start -->

#### Latest C++ SDK (Recommended)

```cpp
// Parse, read, update, and serialize a structured INI payload safely with IniDocument.
std::string UpdateProfileIni(crimson::App& app, std::string_view existingText) {
    crimson::IniDocument doc(app.Client(), existingText);
    if (!doc) return {};
    std::string mode;
    doc.Get("General", "Mode", mode);
    doc.Set("General", "Mode", "Fast");
    return doc.CopyText();
}
```

#### Legacy 1.1.0 C++ SDK

```cpp
std::string UpdateProfileIniLegacy(crimson::Client& client, std::string_view existingText) {
    crimson::IniDocument doc(client, existingText);
    if (!doc) return {};
    doc.Set("General", "Mode", "Fast");
    return doc.CopyText();
}
```

#### C API

```c
void UpdateProfileIniC(const CrimsonModMenuApiV1* api, const char* text, uint32_t len) {
    if (!api || !CRIMSON_API_HAS(*api, ini_parse)) return;
    CrimsonIniHandle h = api->ini_parse(text, len);
    if (!h) return;
    api->ini_set(h, "General", "Mode", "Fast");
    api->ini_release(h);
}
```

<!-- sdk-tabs:end -->

## Lifetime & failure handling

Keep mod_id stable across releases because the managed directory derives from it. Always close handles before replacing files or unregistering. Host persistence and managed logging already use this layout automatically. See [Logging](Logging.md) and [Host persistence](Host-Persistence.md).
