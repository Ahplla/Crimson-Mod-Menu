#Requires -Version 5.1
[CmdletBinding()]
param(
    [Parameter(Mandatory)]
    [ValidateNotNullOrEmpty()]
    [string] $SdkRoot,
    [string] $Generator,
    [switch] $CheckOnly
)

$ErrorActionPreference = 'Stop'

$SdkRoot = (Resolve-Path -LiteralPath $SdkRoot).ProviderPath
foreach ($header in 'include\crimson_mod_menu_api.h', 'include\crimson_mod_menu_enable_api.h', 'include\crimson_mod_menu.hpp') {
    $path = Join-Path $SdkRoot $header
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) {
        throw "Missing public CMM header: $path"
    }
}
if ($CheckOnly) {
    Write-Host "CMM C and C++ entry headers found in $SdkRoot."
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
