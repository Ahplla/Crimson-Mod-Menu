#Requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateNotNullOrEmpty()]
    [string] $SdkRoot,
    [string] $Generator,
    [string] $NativeHostBinary,
    [switch] $CheckOnly
)

$ErrorActionPreference = 'Stop'

$SdkRoot = (Resolve-Path -LiteralPath $SdkRoot).ProviderPath
foreach ($header in 'include\crimson_mod_menu_api.h', 'include\crimson_mod_menu_api_query.h',
    'include\crimson_mod_menu_enable_api.h', 'include\crimson_mod_menu_version.h', 'include\crimson_mod_menu.hpp') {
    $path = Join-Path $SdkRoot $header
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Missing Crimson Mod Menu SDK header: $path"
    }
}
if ($NativeHostBinary) {
    $binary = (Resolve-Path -LiteralPath $NativeHostBinary).ProviderPath
    $dumpbin = (Get-Command dumpbin -CommandType Application).Source
    $imports = & $dumpbin /nologo /imports $binary
    if ($LASTEXITCODE -ne 0) {
        throw "Unable to inspect native renderer imports in $binary"
    }
    $legacy = $imports | Select-String -Pattern '(?i)\b(d2d1\.dll|dwrite\.dll|D2D1CreateFactory|DWriteCreateFactory|CreateDIBSection|CreateDCRenderTarget)\b'
    if ($legacy) {
        $symbols = ($legacy.Matches.Value | Sort-Object -Unique) -join ', '
        throw "Legacy renderer imports remain in ${binary}. Found $symbols."
    }
    Write-Host "No legacy renderer imports found in $binary."
}
if ($CheckOnly) {
    Write-Host "Crimson Mod Menu SDK headers found in $SdkRoot."
    return
}

$probe = Join-Path $PSScriptRoot 'probe'
$build = Join-Path ([IO.Path]::GetTempPath()) ('cmm-probe-' + [guid]::NewGuid().ToString('N'))
$cmake = (Get-Command cmake -CommandType Application).Source
$ctest = (Get-Command ctest -CommandType Application).Source

function Invoke-Checked([string] $Program, [string[]] $Arguments) {
    & $Program @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$(Split-Path -Leaf $Program) failed with exit code $LASTEXITCODE."
    }
}

try {
    $configure = @('-S', $probe, '-B', $build, "-DCMM_SDK_ROOT=$SdkRoot")
    if ($Generator) {
        $configure += @('-G', $Generator)
        if ($Generator -like 'Visual Studio*') {
            $configure += @('-A', 'x64')
        } elseif ($Generator -eq 'Ninja') {
            $configure += @('-DCMAKE_BUILD_TYPE=Release')
        }
    } else {
        $configure += @('-A', 'x64')
    }
    Invoke-Checked $cmake $configure
    Invoke-Checked $cmake @('--build', $build, '--config', 'Release')
    Invoke-Checked $ctest @('--test-dir', $build, '-C', 'Release', '--output-on-failure', '--no-tests=error')
} finally {
    if (Test-Path -LiteralPath $build -PathType Container) {
        $fullBuild = (Resolve-Path -LiteralPath $build).ProviderPath
        $fullTemp = (Resolve-Path -LiteralPath ([IO.Path]::GetTempPath())).ProviderPath
        if ($fullBuild -eq [IO.Path]::GetFullPath($build) -and
            (Split-Path -Parent $fullBuild).TrimEnd('\') -eq $fullTemp.TrimEnd('\')) {
            Remove-Item -LiteralPath $fullBuild -Recurse -Force
        }
    }
}
