<#
.SYNOPSIS
    Optional helper to copy local SPT 5.0 reference DLLs into References\Client
    for completely offline builds without NuGet access.

.DESCRIPTION
    By default, Package.ps1 builds SPT_Butter via public NuGet feeds (no local
    SPT installation required). Run this script only if you want an offline
    local reference snapshot under References\Client\.

.EXAMPLE
    .\CopyReferences.ps1 -SptPath "D:\Games\SPT_5.0"
#>

[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string] $SptPath
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath (Join-Path $SptPath 'EscapeFromTarkov.exe'))) {
    throw "Invalid SptPath '$SptPath': EscapeFromTarkov.exe not found."
}

$dstDir = Join-Path $PSScriptRoot 'References\Client'
if (Test-Path -LiteralPath $dstDir) {
    Remove-Item -LiteralPath $dstDir -Recurse -Force
}
New-Item -ItemType Directory -Path $dstDir -Force | Out-Null

$count = 0
foreach ($srcDir in @(
    (Join-Path $SptPath 'BepInEx\core'),
    (Join-Path $SptPath 'BepInEx\interop'),
    (Join-Path $SptPath 'BepInEx\plugins\sptushonka')
)) {
    if (-not (Test-Path -LiteralPath $srcDir)) { continue }
    Get-ChildItem -LiteralPath $srcDir -Filter '*.dll' -File | ForEach-Object {
        if ($_.Name -eq '__Generated.dll') { return }
        Copy-Item -LiteralPath $_.FullName -Destination (Join-Path $dstDir $_.Name) -Force
        $count++
    }
}

Write-Host "Copied $count reference DLLs into $dstDir" -ForegroundColor Green
Write-Host "You can now build offline with: .\Package.ps1" -ForegroundColor Cyan
