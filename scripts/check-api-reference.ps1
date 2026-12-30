$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$header = [IO.File]::ReadAllText((Join-Path $root 'include/crimson_mod_menu_api.h'))
$docs = [IO.File]::ReadAllText((Join-Path $root 'wiki/ApiReference.md'))
$table = [regex]::Match($header, '(?s)typedef struct CrimsonModMenuApiV1\s*\{(.*?)\} CrimsonModMenuApiV1;').Groups[1].Value -replace '(?m)//.*$', ''
$slots = [regex]::Matches($table, '(?m)\(\*([a-z][a-z0-9_]*)\)\s*\(|^\s*Crimson\w+Fn\s+([a-z][a-z0-9_]*)\s*;')
if (!$slots.Count) { throw 'No public API slots found.' }
for ($i = 0; $i -lt $slots.Count; ++$i) {
    $name = $slots[$i].Groups[1].Value + $slots[$i].Groups[2].Value
    $number = $i + 1
    if ($docs -cnotmatch "(?m)^### $number\. $name\b") {
        throw "Missing API reference for slot $number ($name)."
    }
}
Write-Host "Verified $($slots.Count) API reference entries."
