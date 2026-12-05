# 用官方测试运行器验证真实 Lua 宿主，游戏世界仍为模拟环境。
# Validate the real Lua host with the official runner while the game world remains simulated.
param([string]$Runner)
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
if (-not $Runner) { $Runner = Join-Path $projectRoot 'build\external\official\CDAL-SDK-v0.8.1\bsx\bin\bsx-lua-run.exe' }
if (-not (Test-Path -LiteralPath $Runner)) { throw 'Provide the official BSX Lua runner with -Runner.' }
$testFolder = Join-Path $projectRoot 'build\bsx_lua_tests\sdk_tests'
New-Item -ItemType Directory -Path (Join-Path $testFolder 'lib') -Force | Out-Null
foreach ($name in @('main.lua', 'script.json', 'settings.ini')) {
    Copy-Item -LiteralPath (Join-Path $projectRoot "tests\bsx_lua\$name") -Destination $testFolder -Force
}
Copy-Item -LiteralPath (Join-Path $projectRoot 'sdk\bsx_lua\crimson_menu.lua') -Destination (Join-Path $testFolder 'lib\crimson_menu.lua') -Force
$output = & $Runner $testFolder --mock-world --seconds 1 --fast --no-save
$result = $LASTEXITCODE
$output | Write-Host
if ($result -ne 0 -or -not ($output -match 'PASS: Lua SDK')) { throw 'BSX Lua SDK tests failed' }
& (Join-Path $PSScriptRoot 'stage-bsx-lua.ps1')
& $Runner (Join-Path $projectRoot 'build\bsx_lua\BSX\scripts\crimson_damage_example') --mock-world --seconds 1 --fast --no-save
if ($LASTEXITCODE -ne 0) { throw 'BSX Lua example failed' }
