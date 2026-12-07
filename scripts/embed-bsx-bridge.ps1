# 将编译生成的 CrimsonModMenu.BsxBridge.dll 使用 Deflate 压缩并生成内嵌 C++ 头文件（含 SHA-256 校验值）
# Compress the built CrimsonModMenu.BsxBridge.dll with Deflate and emit an embedded C++ header with its SHA-256 digest
param(
    [Parameter(Mandatory = $true)][string]$InputPath,
    [Parameter(Mandatory = $true)][string]$OutputPath
)

$ErrorActionPreference = 'Stop'

# 读取原始 DLL 字节并计算 SHA-256 校验摘要
# Read raw DLL bytes and compute the SHA-256 verification digest
$resolvedInput = (Resolve-Path -LiteralPath $InputPath).Path
[byte[]]$rawBytes = [System.IO.File]::ReadAllBytes($resolvedInput)
$sha256 = [System.Security.Cryptography.SHA256]::Create()
try {
    [byte[]]$hashBytes = $sha256.ComputeHash($rawBytes)
} finally {
    $sha256.Dispose()
}
$hashHex = ([System.BitConverter]::ToString($hashBytes) -replace '-', '').ToLowerInvariant()

# 使用原始 Deflate 流压缩（对应 miniz tinfl_decompress_mem_to_buf(..., 0)）
# Compress as a raw Deflate stream (matching miniz tinfl_decompress_mem_to_buf(..., 0))
$ms = New-Object System.IO.MemoryStream
try {
    $deflate = New-Object System.IO.Compression.DeflateStream($ms, [System.IO.Compression.CompressionLevel]::Optimal, $true)
    try {
        $deflate.Write($rawBytes, 0, $rawBytes.Length)
    } finally {
        $deflate.Dispose()
    }
    [byte[]]$compressed = $ms.ToArray()
} finally {
    $ms.Dispose()
}

# 生成格式化 C++ 字节数组头文件
# Emit formatted C++ byte-array header
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('// 自动生成文件，请勿手动修改')
[void]$sb.AppendLine('// Auto-generated file; do not edit manually')
[void]$sb.AppendLine('#pragma once')
[void]$sb.AppendLine('#include <cstddef>')
[void]$sb.AppendLine('#include <cstdint>')
[void]$sb.AppendLine()
[void]$sb.AppendLine('namespace cmm::bsx_lua::generated {')
[void]$sb.AppendLine("inline constexpr std::size_t kBsxBridgeUncompressedSize = $($rawBytes.Length)u;")
[void]$sb.AppendLine("inline constexpr std::size_t kBsxBridgeCompressedSize = $($compressed.Length)u;")
[void]$sb.AppendLine("inline constexpr char kBsxBridgeSha256[] = `"$hashHex`";")
[void]$sb.AppendLine('inline constexpr std::uint8_t kBsxBridgeCompressedBytes[] = {')
for ($i = 0; $i -lt $compressed.Length; $i += 16) {
    $end = [Math]::Min($i + 15, $compressed.Length - 1)
    $slice = $compressed[$i..$end] | ForEach-Object { ('0x{0:X2}' -f $_) }
    $comma = if ($end -lt ($compressed.Length - 1)) { ',' } else { '' }
    [void]$sb.AppendLine("    $([string]::Join(', ', $slice))$comma")
}
[void]$sb.AppendLine('};')
[void]$sb.AppendLine('} // namespace cmm::bsx_lua::generated')

$outputDir = [System.IO.Path]::GetDirectoryName([System.IO.Path]::GetFullPath($OutputPath))
if (-not (Test-Path -LiteralPath $outputDir)) {
    New-Item -ItemType Directory -Path $outputDir -Force | Out-Null
}
[System.IO.File]::WriteAllText($OutputPath, $sb.ToString(), [System.Text.Encoding]::UTF8)
