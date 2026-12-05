# 将自己的 SDK 与示例暂存到本地构建目录，不复制官方运行库。
# Stage our SDK and example in the local build directory without copying official runtimes.
$ErrorActionPreference = 'Stop'
$projectRoot = Split-Path -Parent $PSScriptRoot
$destination = Join-Path $projectRoot 'build\bsx_lua\BSX\scripts\crimson_damage_example'
New-Item -ItemType Directory -Path (Join-Path $destination 'lib') -Force | Out-Null
foreach ($name in @('main.lua', 'script.json', 'settings.ini')) {
    Copy-Item -LiteralPath (Join-Path $projectRoot "examples\bsx_lua\damage_multiplier\$name") -Destination $destination -Force
}
Copy-Item -LiteralPath (Join-Path $projectRoot 'sdk\bsx_lua\crimson_menu.lua') -Destination (Join-Path $destination 'lib\crimson_menu.lua') -Force
Copy-Item -LiteralPath (Join-Path $projectRoot 'LICENSE') -Destination (Join-Path $projectRoot 'build\bsx_lua\LICENSE') -Force
Write-Host "Staged BSX Lua example: $destination"
