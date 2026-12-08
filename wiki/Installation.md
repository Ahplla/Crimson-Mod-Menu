# Installation

## Requirements

Use the Windows x64 edition of Crimson Desert and an ASI loader configured for the game. CrimsonModMenu.asi is the menu plugin. Each participating mod also needs its own installed plugin and Crimson Mod Menu integration.

The menu supports Direct3D 12 and Direct3D 11 presentation. Overlay render callbacks expose SDR, scRGB, and HDR10 display information so a mod can adapt its drawing.

## Install

1. Close Crimson Desert.
2. Download CrimsonModMenu.asi from [Nexus Mods](https://www.nexusmods.com/crimsondesert/mods/4701).
3. Open the game's installation directory and locate bin64.
4. Place CrimsonModMenu.asi in bin64, following your ASI loader's loading instructions.
5. Install the compatible mods you want to use according to their installation instructions.
6. Launch the game and press F5 after the game window is ready.

Mod authors developing C++, C, or BSX Lua plugins download the public SDK headers and Lua wrapper directly from the [Crimson Mod Menu GitHub repository](https://github.com/dofo7777/Crimson-Mod-Menu) in the [include folder](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/include) and [sdk bsx_lua folder](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/sdk/bsx_lua). See [API Quickstart](Quickstart.md) and [C++ Client and Helpers](Cpp.md).

Mod authors using AI coding assistants can also use the integration prompt from sdk/skills/crimson-mod-menu-integration ([GitHub folder](https://github.com/dofo7777/Crimson-Mod-Menu/tree/master/sdk/skills/crimson-mod-menu-integration)). Start a conversation, add the target mod project, and send the following instruction with your local Windows checkout path:

```text
Follow the Crimson Mod Menu integration instructions in:
A:\path\to\Crimson-Mod-Menu\sdk\skills\crimson-mod-menu-integration\SKILL.md
and:
A:\path\to\Crimson-Mod-Menu\sdk\skills\crimson-mod-menu-integration\references\MIGRATION_GUIDE.md
Integrate this mod with Crimson Mod Menu, validate it locally for Windows x64, and report any remaining runtime tests.
```

Ask the assistant to follow the prompt for every integration task in that conversation.

For a default Steam installation, the menu plugin location is C:\Program Files (x86)\Steam\steamapps\common\Crimson Desert\bin64\CrimsonModMenu.asi.

The menu creates its configuration at Bin64\CrimsonModMenu\CrimsonModMenu\CrimsonModMenu.ini when an existing configuration is absent. See [Configuration](Configuration.md) for the available options.

Keep the supplied LICENSE text and third party notices with the host package when redistributing it with a mod.

## First launch

Open the menu with F5, or use LB + View on an Xbox style controller. The list contains the menu's own settings and mods that have registered with it. Select a mod to open its homepage or settings tabs.

Try changing a simple setting, then use the Save prompt. Restart the game and check that the setting returns as expected. Persistence is provided by the participating mod.

## Update

Close the game, retain a copy of the CrimsonModMenu folder, which holds the host configuration at CrimsonModMenu\CrimsonModMenu.ini together with every mod folder, then replace CrimsonModMenu.asi with the intended version. Keep each participating mod aligned with the API compatibility information supplied for that version.

After updating, open the menu and check the installed mods, their tabs, and any custom overlays. Product and API versions are described in [Versions](Versions.md).

## Remove

Close the game and remove CrimsonModMenu.asi from the loader's plugin location. Retaining the CrimsonModMenu folder preserves the menu configuration for a later installation. Review each dependent mod's requirements before changing its installation.
