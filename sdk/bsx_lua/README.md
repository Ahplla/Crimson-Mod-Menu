# Crimson Mod Menu Lua SDK

Download `crimson_menu.lua` from the `sdk/bsx_lua/` folder on GitHub (https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/sdk/bsx_lua) and copy it into your BSX Lua script's `lib/` folder, then load it with `require("lib.crimson_menu")`. This independent MIT module wraps standard BSX MCM, validation, error reporting and cleanup. Existing MCM scripts also work with the native adapter without adopting it.

The [SDK guide](../../wiki/BSX-Lua-SDK.md) documents options, methods and a complete usage example. The [integration guide](../../wiki/BSX-Lua.md) explains compatibility and limitations.

Run scripts/stage-bsx-lua.ps1 to prepare the damage example under build/bsx_lua. Run scripts/test-bsx-lua.ps1 with -Runner pointing to the official bsx-lua-run.exe to validate the SDK and example in a simulated world. Staging contains our Lua module and example; official BSX and CDAL runtime files are installed separately.
