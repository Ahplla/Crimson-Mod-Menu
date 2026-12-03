[CmdletBinding()]
param(
    [switch]$SkipTests,
    [switch]$SkipBuild,
    [string]$SevenZipPath = $env:CRIMSON_MOD_MENU_7ZIP
)

# 先执行同一正式构建，再将 ASI 与许可证打包为 7z（BCJ + LZMA2 -mx=9）；默认配置由 ASI 首次启动时创建。
# Run the official build first, then pack the ASI and license notices into a 7z archive (BCJ + LZMA2 -mx=9); default INI is created on first launch.
$ErrorActionPreference = "Stop"
$projectRoot = Split-Path -Parent $PSScriptRoot
$workspaceRoot = Split-Path -Parent $projectRoot
$wkRoot = Join-Path (Split-Path -Parent $workspaceRoot) 'WK'
$buildScript = Join-Path $PSScriptRoot "build.ps1"

function Resolve-SevenZipExecutable {
    param([string]$RequestedPath)

    if (-not [string]::IsNullOrWhiteSpace($RequestedPath)) {
        if (Test-Path -LiteralPath $RequestedPath -PathType Leaf) {
            return (Resolve-Path -LiteralPath $RequestedPath).Path
        }
        $requestedCommand = Get-Command $RequestedPath -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($requestedCommand) { return $requestedCommand.Source }
        throw "7-Zip was not found at the requested path: $RequestedPath"
    }

    $candidates = @(
        (Join-Path $projectRoot 'tools\toolchains\7zip\7z.exe'),
        (Join-Path $projectRoot 'tools\native\7z.exe'),
        (Join-Path $workspaceRoot 'tools\toolchains\7zip\7z.exe'),
        (Join-Path $workspaceRoot 'tools\native\7z.exe'),
        (Join-Path $wkRoot 'toolchains\7zip\7z.exe'),
        (Join-Path $wkRoot 'toolchains\native\7z.exe')
    )
    if (-not [string]::IsNullOrWhiteSpace($env:ProgramFiles)) {
        $candidates += Join-Path $env:ProgramFiles '7-Zip\7z.exe'
    }
    if (-not [string]::IsNullOrWhiteSpace(${env:ProgramFiles(x86)})) {
        $candidates += Join-Path ${env:ProgramFiles(x86)} '7-Zip\7z.exe'
    }
    foreach ($candidate in $candidates) {
        if (Test-Path -LiteralPath $candidate -PathType Leaf) {
            return (Resolve-Path -LiteralPath $candidate).Path
        }
    }

    $pathCommand = Get-Command '7z.exe' -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($pathCommand) { return $pathCommand.Source }
    throw '7-Zip was not found. Set CRIMSON_MOD_MENU_7ZIP or pass -SevenZipPath.'
}

if (-not $SkipBuild) {
    if ($SkipTests) {
        & $buildScript -SkipTests
    } else {
        & $buildScript
    }
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed with exit code $LASTEXITCODE"
    }
}

$buildDirectory = Join-Path $projectRoot "build"
$packageDirectory = Join-Path $projectRoot "package"
$versionHeader = Join-Path $projectRoot "include\crimson_mod_menu_version.h"
$changelog = Join-Path $projectRoot "CHANGELOG.bbcode"
$sevenZip = Resolve-SevenZipExecutable $SevenZipPath

if (-not (Test-Path -LiteralPath $versionHeader -PathType Leaf)) {
    throw "Missing version source: $versionHeader"
}
$versionText = Get-Content -LiteralPath $versionHeader -Raw
$versionMatch = [regex]::Match(
    $versionText,
    '#define\s+CRIMSON_MOD_MENU_VERSION_STRING\s+"([0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.-]+)?)"'
)
if (-not $versionMatch.Success) {
    throw "Unable to read CRIMSON_MOD_MENU_VERSION_STRING from $versionHeader"
}
$version = $versionMatch.Groups[1].Value

# 正式打包前必须存在与当前版本完全匹配的英文更新日志条目。
# A matching release entry in CHANGELOG.bbcode is required before packaging.
if (-not (Test-Path -LiteralPath $changelog -PathType Leaf)) {
    throw "Missing changelog: $changelog"
}
$changelogText = Get-Content -LiteralPath $changelog -Raw
$changelogVersionPattern = '(?m)^\[size=4\]\[b\]' + [regex]::Escape($version) + '\s+-\s+\d{4}-\d{2}-\d{2}\[/b\]\[/size\]\s*$'
if (-not [regex]::IsMatch($changelogText, $changelogVersionPattern)) {
    throw "CHANGELOG.bbcode has no release entry for version $version"
}

$package = Join-Path $packageDirectory "CrimsonModMenu-$version.7z"
$candidatePackage = Join-Path $buildDirectory "package-staging\CrimsonModMenu-$version.7z.pending"
$builtAsi = Join-Path $buildDirectory "CrimsonModMenu.asi"
$builtLicense = Join-Path $projectRoot "LICENSE"
$builtNotices = Join-Path $projectRoot "Licenses.txt"
foreach ($required in @($builtAsi, $builtLicense, $builtNotices)) {
    if (-not (Test-Path -LiteralPath $required -PathType Leaf)) {
        throw "Missing required package input: $required"
    }
}

$stagingDirectory = Join-Path $buildDirectory "package-staging"
if (Test-Path -LiteralPath $stagingDirectory) {
    $resolvedBuildDirectory = [System.IO.Path]::GetFullPath($buildDirectory).TrimEnd('\')
    $resolvedStagingDirectory = [System.IO.Path]::GetFullPath($stagingDirectory).TrimEnd('\')
    if (-not $resolvedStagingDirectory.StartsWith(
        $resolvedBuildDirectory + '\',
        [StringComparison]::OrdinalIgnoreCase
    )) {
        throw "Refusing to clean a staging directory outside the project build folder: $resolvedStagingDirectory"
    }
    Remove-Item -LiteralPath $stagingDirectory -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $stagingDirectory | Out-Null

$asiInput = Join-Path $stagingDirectory "CrimsonModMenu.asi"
$licenseInput = Join-Path $stagingDirectory "LICENSE"
$noticesInput = Join-Path $stagingDirectory "Licenses.txt"
Copy-Item -LiteralPath $builtAsi -Destination $asiInput -Force
Copy-Item -LiteralPath $builtLicense -Destination $licenseInput -Force
Copy-Item -LiteralPath $builtNotices -Destination $noticesInput -Force

New-Item -ItemType Directory -Force -Path $packageDirectory | Out-Null
if (Test-Path -LiteralPath $candidatePackage -PathType Leaf) {
    Remove-Item -LiteralPath $candidatePackage -Force
}
$previousPackageBytes = $null
if (Test-Path -LiteralPath $package -PathType Leaf) {
    $previousPackageBytes = (Get-Item -LiteralPath $package).Length
}

Push-Location -LiteralPath $stagingDirectory
try {
    # 7z：BCJ 预处理 x86/x64 跳转地址，再以 LZMA2 Ultra (-mx=9) 压缩。
    # 7z: BCJ pre-filters x86/x64 branch targets, followed by LZMA2 Ultra (-mx=9) compression.
    $archiveOutput = & $sevenZip a -t7z -m0=BCJ -m1=LZMA2 -mx=9 `
        "-w$stagingDirectory" $candidatePackage 'CrimsonModMenu.asi' 'LICENSE' 'Licenses.txt' -y 2>&1
    $archiveExitCode = $LASTEXITCODE
} finally {
    Pop-Location
}
if ($archiveExitCode -ne 0) {
    $archiveDetails = $archiveOutput -join [Environment]::NewLine
    throw "7-Zip packaging failed with exit code $archiveExitCode. $archiveDetails"
}
if (-not (Test-Path -LiteralPath $candidatePackage -PathType Leaf)) {
    throw "7-Zip did not create the expected archive: $candidatePackage"
}

# 校验压缩包可解压，且 ASI 二进制 SHA256 与编译产物一致。
# Verify archive integrity and ensure extracted CrimsonModMenu.asi matches input SHA256.
$integrityOutput = & $sevenZip t -t7z $candidatePackage 2>&1
if ($LASTEXITCODE -ne 0) {
    throw "7z integrity test failed: $($integrityOutput -join [Environment]::NewLine)"
}
$verificationDirectory = Join-Path $stagingDirectory 'package-verify'
New-Item -ItemType Directory -Force -Path $verificationDirectory | Out-Null
$extractOutput = & $sevenZip x -t7z -y "-o$verificationDirectory" $candidatePackage 2>&1
if ($LASTEXITCODE -ne 0) {
    throw "7z extraction test failed: $($extractOutput -join [Environment]::NewLine)"
}
$extractedAsi = Join-Path $verificationDirectory 'CrimsonModMenu.asi'
if (-not (Test-Path -LiteralPath $extractedAsi -PathType Leaf)) {
    throw '7z extraction did not contain CrimsonModMenu.asi'
}
$inputHash = (Get-FileHash -LiteralPath $asiInput -Algorithm SHA256).Hash
$extractedHash = (Get-FileHash -LiteralPath $extractedAsi -Algorithm SHA256).Hash
if ($inputHash -ne $extractedHash) {
    throw '7z extraction failed ASI SHA256 verification'
}
Move-Item -LiteralPath $candidatePackage -Destination $package -Force

$packageFile = Get-Item -LiteralPath $package
$inputBytes = (Get-Item -LiteralPath $asiInput).Length
$result = [PSCustomObject]@{
    Version = $version
    Output = $packageFile.FullName
    Bytes = $packageFile.Length
    UncompressedAsiBytes = $inputBytes
    CompressionMethod = 'BCJ + LZMA2'
    CompressionLevel = 9
    AsiSHA256 = $inputHash
    ExtractionVerified = $true
    CompressedPercent = [Math]::Round(($packageFile.Length * 100.0) / $inputBytes, 2)
    PreviousPackageBytes = $previousPackageBytes
    BuildRun = -not $SkipBuild
    TestsRun = (-not $SkipBuild) -and (-not $SkipTests)
}
$result | ConvertTo-Json
Remove-Item -LiteralPath $stagingDirectory -Recurse -Force
