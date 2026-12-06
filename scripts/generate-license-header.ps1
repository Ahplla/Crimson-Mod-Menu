# 文件用途：将许可与第三方声明转换为编译期嵌入字节数组
# File purpose: convert license and third-party notices into an embedded byte array
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$InputPath,
    [Parameter(Mandatory = $true)]
    [string]$OutputPath
)

$ErrorActionPreference = "Stop"
$resolvedInput = (Resolve-Path -LiteralPath $InputPath).Path
# 嵌入许可与声明清单的完整 UTF-8 正文；分发包同时提供可读的 Licenses.txt。
# Embed the complete UTF-8 notice manifest; the distribution also includes the readable Licenses.txt.
[byte[]]$bytes = [System.IO.File]::ReadAllBytes($resolvedInput)
$outputDirectory = [System.IO.Path]::GetDirectoryName([System.IO.Path]::GetFullPath($OutputPath))
if (-not (Test-Path -LiteralPath $outputDirectory)) {
    [System.IO.Directory]::CreateDirectory($outputDirectory) | Out-Null
}

$builder = [System.Text.StringBuilder]::new()
[void]$builder.AppendLine("#pragma once")
[void]$builder.AppendLine("")
[void]$builder.AppendLine("// 自动生成的第三方许可正文（来源于 Licenses.txt）")
[void]$builder.AppendLine("// Auto-generated third party notices (from Licenses.txt)")
[void]$builder.AppendLine("namespace cmm_generated {")
[void]$builder.AppendLine("inline constexpr unsigned char kLicenses[] = {")
for ($index = 0; $index -lt $bytes.Length; $index += 16) {
    $end = [Math]::Min($index + 16, $bytes.Length)
    $values = for ($cursor = $index; $cursor -lt $end; ++$cursor) {
        "0x{0:x2}" -f $bytes[$cursor]
    }
    [void]$builder.Append("    ")
    [void]$builder.Append(($values -join ", "))
    [void]$builder.AppendLine(",")
}
[void]$builder.AppendLine("    0x00")
[void]$builder.AppendLine("};")
[void]$builder.AppendLine("// 结束生成的许可命名空间。")
[void]$builder.AppendLine("// End the generated license namespace.")
[void]$builder.AppendLine("}")

$utf8WithoutBom = [System.Text.UTF8Encoding]::new($false)
[System.IO.File]::WriteAllText([System.IO.Path]::GetFullPath($OutputPath), $builder.ToString(), $utf8WithoutBom)
