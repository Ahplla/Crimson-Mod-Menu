# Skill Installation & Probe Usage

## Installing the Skill

Copy the sdk/skills/crimson-mod-menu-integration folder from the Crimson Mod Menu repository into your AI coding assistant's skills directory:

1. Claude Code: ~/.claude/skills/crimson-mod-menu-integration (user wide), or .claude/skills/crimson-mod-menu-integration inside a mod project.
2. Codex: $CODEX_HOME/skills/crimson-mod-menu-integration (or ~/.codex/skills/crimson-mod-menu-integration when CODEX_HOME is unset).
3. Antigravity & Gemini: ~/.gemini/antigravity/skills/crimson-mod-menu-integration (or .agent/skills/crimson-mod-menu-integration inside a workspace).

### Prompt Only Setup (Without Installing the Skill Folder)

If your assistant or environment does not load skill folders, copy sdk/skills/crimson-mod-menu-integration/SKILL.md and sdk/skills/crimson-mod-menu-integration/references/MIGRATION_GUIDE.md into your system prompt, CLAUDE.md, AGENTS.md, or paste them directly at the start of your prompt alongside the target repository URL https://github.com/dofo7777/Crimson-Mod-Menu.

Then open your mod project and invoke /crimson-mod-menu-integration (Claude Code) or $crimson-mod-menu-integration (Codex & Antigravity), or ask the assistant to follow the crimson-mod-menu-integration skill.

## Running the Local ABI Probe

From the crimson-mod-menu-integration skill folder in PowerShell, point -SdkRoot to a local Crimson Mod Menu repository checkout or SDK directory containing include/:

```powershell
.\scripts\Validate-Integration.ps1 -SdkRoot 'C:\path\to\Crimson-Mod-Menu'
```

Requirements: Windows, PowerShell 5.1 or later, CMake 3.25+, and a Visual Studio x64 C++ toolchain. Pass -Generator to select a specific Visual Studio generator, or -CheckOnly to verify the public entry headers without building.

The probe compiles the integration templates and loads a synthetic CrimsonModMenu.asi fixture to exercise API negotiation, older prefixes, malformed tables, registration, and settings callbacks. When tests/unit_tests/test_api_v1_layout.h is present in -SdkRoot, it also validates upstream x64 struct layout assertions. Always test the built Release x64 .asi against a real Crimson Mod Menu host in game to verify full capabilities, INI I O, and gameplay behavior.
