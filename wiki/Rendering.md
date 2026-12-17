# Rendering and display

Crimson Mod Menu provides Present and DirectComposition for the menu and command overlays. Change the renderer under General, Configuration & Saving, then restart the game. The same setting is available in CrimsonModMenu.ini. See [renderer settings](Configuration.md#switching-the-overlay-renderer).

| Renderer | When to use it | Registered layers |
| --- | --- | --- |
| Present | Use the default when the menu and overlays display correctly with the game renderer. | Supports command and native Present callbacks. |
| DirectComposition | Try this when another overlay or graphics tool interferes with in-game presentation. | Supports command callbacks. Native game Present callbacks and game-frame sampling are unavailable. |

See [drawing layers](Overlays.md) for callback responsibilities and the conditions for submitting a layer. An API table member can be present even when the active renderer cannot provide a particular effect. Prepare a fallback and check the result of the actual request.

## Text and scale

The menu chooses the game font for the active language and falls back to installed fonts. For host-rendered text use a null custom_font_family. Overlay positions use screen pixels. The menu, custom rows and custom pages use virtual coordinates and scale with the viewport. See [fonts](Fonts.md) and [custom pages](Pages.md).

## Verifying display and performance

Test the same view with the menu closed and open. Keep resolution, HDR mode, frame generation and Wine or Proton version fixed between comparisons. Verify the menu and registered overlays after changing window size and restarting the game with each renderer. In HDR, check text contrast and panel colors against the same scene before and after changing display mode.

Enable Record performance diagnostics to compare the host and mod drawing costs separately. The compact performance overlay adds a white frame rate history line. For a rendering problem include the renderer selection, display mode and the affected view. See [performance diagnostics](Usage.md#read-performance-diagnostics) and [troubleshooting](Troubleshooting.md).
