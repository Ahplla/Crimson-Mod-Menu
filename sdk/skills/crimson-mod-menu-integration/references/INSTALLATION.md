# Integration Prompt & Probe Usage

## Using the Integration Prompt

Download the sdk/skills/crimson-mod-menu-integration folder from the Crimson Mod Menu repository. Start a conversation in an AI coding assistant that can read the local Windows files you provide, add the target mod project and the downloaded integration folder to that conversation, then send this instruction:

```text
Follow the Crimson Mod Menu integration instructions in:
A:\path\to\Crimson-Mod-Menu\sdk\skills\crimson-mod-menu-integration\SKILL.md
and:
A:\path\to\Crimson-Mod-Menu\sdk\skills\crimson-mod-menu-integration\references\MIGRATION_GUIDE.md
Integrate this mod with Crimson Mod Menu, validate it locally for Windows x64, and report any remaining runtime tests.
```

Replace the Windows path with the location of your Crimson Mod Menu checkout. Ask the assistant to follow the prompt for every integration task in that conversation.

## Running the Local ABI Probe

From the crimson-mod-menu-integration skill folder in PowerShell, point -SdkRoot to a local Crimson Mod Menu repository checkout or SDK directory containing include/:

```powershell
.\scripts\Validate-Integration.ps1 -SdkRoot 'C:\path\to\Crimson-Mod-Menu'
```

Requirements: Windows, PowerShell 5.1 or later, CMake 3.25+, and a Visual Studio x64 C++ toolchain. Pass -Generator to select a specific Visual Studio generator, or -CheckOnly to verify the public entry headers and the required enable API header without building.

The probe compiles the integration templates and loads a synthetic CrimsonModMenu.asi fixture to exercise API negotiation, older prefixes, malformed tables, registration, and settings callbacks in all 15 languages. The full fixture covers the target table through set_item_function_icon in 1.6.0 (984 bytes on Windows x64). It also exercises shorter prefixes and missing pointers. For a migrated mod, compare independent references with actual captures using [Localization checks](LOCALIZATION.md). When tests/unit_tests/test_api_v1_layout.h is present in -SdkRoot, it also validates upstream x64 struct layout assertions. Always test the built Release x64 .asi against a real Crimson Mod Menu host in game to verify full capabilities, INI I/O, and gameplay behavior.
