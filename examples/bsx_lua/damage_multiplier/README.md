# Crimson Mod Menu Damage Example

This BSX Lua example applies a damage-dealt multiplier through game.hooks, backed by CDAL. It uses the Crimson Mod Menu Lua SDK for settings and cleanup. Its ordinary BSX MCM panel also appears in the preview Crimson Mod Menu adapter.

Run scripts/stage-bsx-lua.ps1 from the project root. Copy the staged BSX/scripts/crimson_damage_example folder into the game's bin64/BSX/scripts folder. Install official CDAL and BSX separately. Approve this script for Changes through BSX and enable [Lua] ServerCommands=1 in BSX.Lua.dll.ini. Native approval is not required.

The initial multiplier is 2, with a supported range of 0 through 20. Enable controls the owned hook participant. Save INI persists the settings and Reset Defaults restores the schema values. Retry applying damage retries after a refusal; the world-ready event also retries automatically. Failures appear in the BSX log and a toast.

For real-game validation, compare repeated hits with the same attacker, target and attack at multipliers 1 and 2, then disable the effect and verify normal damage. Save, restart and verify persistence. Reload while the menu is open and confirm there is only one active damage participant. Other combat mechanics may affect observed values.

The official runner passes with a simulated world. Real-game damage and overlay coexistence have not yet been validated.
