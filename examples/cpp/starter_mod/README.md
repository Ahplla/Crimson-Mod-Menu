# Crimson Mod Menu C++ Starter Mod

This example builds `starter_mod.asi` using only the header-only C++ SDK (`include/crimson_mod_menu.hpp`).

- Public SDK headers on GitHub (`include/`): https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include
- Starter mod folder on GitHub (`examples/cpp/starter_mod/`): https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/examples/cpp/starter_mod

To use the SDK in an external mod project, copy all five headers from `include/` (`crimson_mod_menu.hpp`, `crimson_mod_menu_api.h`, `crimson_mod_menu_api_query.h`, `crimson_mod_menu_enable_api.h`, `crimson_mod_menu_version.h`) into your project's include folder and `#include "crimson_mod_menu.hpp"`.

It demonstrates how `crimson::App` handles connection, host-managed logging, automatic persistence restore, localization, bound atomic settings, hotkeys, dialogs, toasts, and managed hooks without manual C callback plumbing. It also shows current menu features: a radial-wheel ON/OFF toggle kept in sync via `UpdateRadialToggle` (required when state changes outside menu input, e.g. the quick-toggle hotkey, because `SetBool` does not fire `on_change`), and a color setting bound to `Setting<CrimsonColorRGBA>` (colors stay in sRGB; under HDR10 the host composites the menu in linear space).

## Filter demo overlay

The mod also registers its own overlay layer (`filter_demo`, toggle: **General → Filter demo overlay**) that draws eight demo panels over the game screen without touching the host menu's appearance:

- **Layer Blur** — `CRIMSON_LAYER_BLUR` on the layer's own content (frosted-glass look).
- **Drop Shadow** — `CRIMSON_LAYER_SHADOW` with offset, radius and color.
- **Game Frame Backdrop** — `include_game_frame = 1` + blur: the Present backend (hooked D3D11/D3D12 present path) copies the real game frame into the layer target, so the panel blurs the actual game screen behind it. The copy demand arms one frame ahead, so the first frame may lack the backdrop; under HDR PQ a format mismatch makes the host degrade the layer with a logged line. Other backends refuse the batch (submit returns 0), which the mod logs once.
- **Blend Modes** — Multiply / Screen / Add circles over a gray backdrop.
- **Shape Gradients** — radial-gradient circle and conic-gradient rounded rect (mirror tiling).
- **Noise Filter** — `CRIMSON_LAYER_NOISE` deterministic film grain (amount + seed).
- **Color Matrix + Tint** — sepia `CRIMSON_LAYER_COLOR_MATRIX` (5x4 row-major, last row additive) chained with `CRIMSON_LAYER_TINT`.
- **Offscreen @aux/@aux2** — named offscreen surfaces (kinds 21/22/23) drawn into and sampled back as bitmaps, the second with Add blending.

Implementation notes (matching host behavior in `src/api/cmm_api_v1.cpp`): batches that use blend modes, gradient paint fields, offscreen scopes or the game frame must stay text-free so they delegate to the GPU instance-batch route (D3D11/D3D12); captions live in a separate text batch. Layer scopes are hand-rolled as explicit `CRIMSON_DRAW_LAYER_BEGIN`/`CRIMSON_DRAW_LAYER_END` pairs because the wrapper's `DrawList::Layer()` closes with `STATE_POP`, which the GPU batch route does not translate into a layer end. Every batch's submit result is checked and a refusal is logged once (category `filter_demo`).
