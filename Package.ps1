<#
.SYNOPSIS
    One-click build, unit test, and release packaging script for SPT_Butter.

.DESCRIPTION
    1. Compiles the native AVX2+FMA3 & x64 hook library (Native\bin\SPT_ButterNative.dll)
       reproducibly using MinGW-w64 LLVM Clang + lld (no MSVC required).
    2. Compiles and runs all open-source C/SIMD & hook unit tests in Native\tests\.
    3. Compiles SPT_Butter.Client.dll (.NET 10) using public NuGet feeds by default
       (no local SPT install required), or uses local references when -SptPath is passed
       or References\Client\ exists from CopyReferences.ps1.
    4. Stages the BepInEx plugin layout, LICENSE, README.md, and SHA256SUMS.txt and
       creates dist\SPT_Butter-v<Version>-SPT5.0.x.zip.

.EXAMPLE
    .\Package.ps1
    .\Package.ps1 -SptPath "D:\Games\SPT_5.0"
    .\Package.ps1 -SkipTests
#>

[CmdletBinding()]
param(
    [string] $SptPath = '',
    [string] $SptTag = 'SPT5.0.x',
    [switch] $SkipTests,
    [switch] $SkipClean
)

$ErrorActionPreference = 'Stop'
$ScriptRoot = $PSScriptRoot

function Write-Step([string] $Msg) {
    Write-Host "[$(Get-Date -Format 'HH:mm:ss')] $Msg" -ForegroundColor Cyan
}

# Resolve Clang (prefer MinGW-w64 GNU target Clang)
function Resolve-ClangPath {
    $candidates = @()
    $cmds = Get-Command 'clang' -All -ErrorAction SilentlyContinue
    if ($cmds) { $candidates += ($cmds | ForEach-Object { $_.Source }) }
    foreach ($prefix in @($env:MINGW_PREFIX, $env:MSYSTEM_PREFIX)) {
        if ($prefix) { $candidates += (Join-Path $prefix 'bin\clang.exe') }
    }
    $candidates += @(
        'C:\msys64\ucrt64\bin\clang.exe',
        'C:\msys64\mingw64\bin\clang.exe',
        'C:\msys64\clang64\bin\clang.exe',
        'D:\a\_temp\msys64\ucrt64\bin\clang.exe',
        'D:\a\_temp\msys64\mingw64\bin\clang.exe',
        'D:\a\_temp\msys64\clang64\bin\clang.exe',
        (Join-Path $env:USERPROFILE 'scoop\apps\mingw-winlibs-llvm-msvcrt\current\bin\clang.exe')
    )
    foreach ($c in ($candidates | Select-Object -Unique)) {
        if ($c -and (Test-Path -LiteralPath $c)) {
            $ver = (& $c --version 2>&1 | Out-String)
            if ($ver -match 'windows-gnu|mingw') {
                return $c
            }
        }
    }
    throw "MinGW-w64 Clang (x86_64-w64-windows-gnu) not found. Install MSYS2 MINGW64 clang+lld or WinLibs LLVM-MinGW."
}

# 1. Read version metadata from Directory.Build.props
$propsPath = Join-Path $ScriptRoot 'Directory.Build.props'
if (-not (Test-Path -LiteralPath $propsPath)) {
    throw "Directory.Build.props not found at '$propsPath'."
}
[xml]$propsXml = Get-Content -LiteralPath $propsPath -Raw -Encoding UTF8
$version = ([string]($propsXml.Project.PropertyGroup | Where-Object { $_.Version } | Select-Object -First 1 -ExpandProperty Version)).Trim()
if ([string]::IsNullOrWhiteSpace($version)) {
    throw 'Could not determine <Version> from Directory.Build.props.'
}

$clangExe = Resolve-ClangPath
$clangBinDir = Split-Path -Parent $clangExe
if (-not ($env:PATH -split ';' | Where-Object { $_ -eq $clangBinDir })) {
    $env:PATH = "$clangBinDir;$env:PATH"
}

$dotnetCmd = Get-Command 'dotnet' -ErrorAction SilentlyContinue
if (-not $dotnetCmd) {
    throw '.NET SDK (10.0+) not found in PATH.'
}

Write-Step "=== SPT_Butter v$version One-Click Build & Package ==="
Write-Host "  Clang  : $clangExe"
Write-Host "  Dotnet : $((& $dotnetCmd.Source --version).Trim())"

# 2. Build Native DLL
$nativeDir = Join-Path $ScriptRoot 'Native'
$nativeBin = Join-Path $nativeDir 'bin'
New-Item -ItemType Directory -Path $nativeBin -Force | Out-Null

$cSources = @(
    'perfopt_stubs.S',
    'perfopt_patch_util.c',
    'perfopt_bot_simd.c',
    'perfopt_overlap_cache.c',
    'perfopt_raycast_cache.c',
    'perfopt_scc_hook.c',
    'perfopt_bot_ray_hook.c',
    'perfopt_overlap_hook.c',
    'perfopt_ground_ray_hook.c',
    'perfopt_bot_late_hook.c',
    'perfopt_bot_hearing_hook.c',
    'perfopt_bot_trig_hook.c',
    'perfopt_bot_motion_hook.c',
    'perfopt_bots_ctrl_hook.c',
    'perfopt_phys_sim_hook.c',
    'perfopt_armor_log_opt.c',
    'perfopt_cover_pair_hook.c',
    'perfopt_vision_batch_hook.c',
    'perfopt_bot_combat_hook.c',
    'perfopt_overlap_ln_hook.c',
    'perfopt_audio_hook.c',
    'perfopt_culling_fence.c',
    'perfopt_unity_engine_patch.c',
    'perfopt_unity_cull_lod_opt.c',
    'perfopt_unity_hotpath_opt.c',
    'perfopt_unity_anim_filter.c',
    'perfopt_cycle_meter.c'
) | ForEach-Object { Join-Path $nativeDir $_ }

$nativeDll = Join-Path $nativeBin 'SPT_ButterNative.dll'
$clangFlags = @(
    '-O3', '-mavx2', '-mfma', '-mcx16', '-ffast-math', '-fno-math-errno',
    '-shared', '-Wall', '-Wextra',
    '-fuse-ld=lld', '-Wl,--no-insert-timestamp',
    "-ffile-prefix-map=$ScriptRoot=.", '-fno-ident'
)

Write-Step 'Compiling SPT_ButterNative.dll...'
$prevEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
$nativeOut = & $clangExe @clangFlags -o $nativeDll @cSources 2>&1
$rc = $LASTEXITCODE
$ErrorActionPreference = $prevEap
if ($rc -ne 0) {
    Write-Host ($nativeOut -join "`n")
    throw "Native compilation failed with exit code $rc"
}
$nativeSha = (Get-FileHash -LiteralPath $nativeDll -Algorithm SHA256).Hash
Write-Host ("  Built SPT_ButterNative.dll ({0:N1} KB, SHA256={1})" -f ((Get-Item $nativeDll).Length / 1KB), $nativeSha) -ForegroundColor Green

# 3. Compile & Run Native Unit Tests
if (-not $SkipTests) {
    Write-Step 'Compiling and running Native C/SIMD & x64 hook unit tests...'
    $testSources = @(
        'perfopt_stubs.S',
        'perfopt_patch_util.c',
        'perfopt_simd_bench.c',
        'tests\bench_mocks.c',
        'tests\test_part1_simd_caches_scc.c',
        'tests\test_part2_physics_ai_hooks.c',
        'tests\test_part3_audio_culling_unity_fences.c',
        'tests\test_part4_unity_cull_lod_hotpath.c',
        'tests\test_part5_wave5_adaptive.c',
        'tests\test_part6_wave6.c'
    ) | ForEach-Object { Join-Path $nativeDir $_ }

    $testExe = Join-Path $nativeBin 'butter_unit_tests.exe'
    $ErrorActionPreference = 'Continue'
    $tbOut = & $clangExe -O3 -mavx2 -mfma -mcx16 -ffast-math -fno-math-errno -I $nativeDir -o $testExe @testSources $nativeDll 2>&1
    $rcTb = $LASTEXITCODE
    $ErrorActionPreference = $prevEap
    if ($rcTb -ne 0) {
        Write-Host ($tbOut -join "`n")
        throw "Unit test compilation failed with exit code $rcTb"
    }

    $env:PATH = "$nativeBin;$env:PATH"
    $testOutput = & $testExe
    if ($LASTEXITCODE -ne 0) {
        Write-Host ($testOutput -join "`n")
        throw "Native unit tests exited with code $LASTEXITCODE"
    }
    $failLines = $testOutput | Where-Object { $_ -match 'FAILS=[1-9]' -or $_ -match 'MISMATCHES=[1-9]' }
    if ($failLines) {
        Write-Host ($testOutput -join "`n")
        throw "Native unit test assertion failure detected."
    }
    $passedCount = @($testOutput | Where-Object { $_ -match 'FAILS=0|MISMATCHES=0' }).Count
    Write-Host "  All $passedCount native verification suites PASSED (0 failures)." -ForegroundColor Green
}

# 4. Build Managed C# Plugin (.NET 10)
Write-Step 'Building SPT_Butter.Client.dll (.NET 10)...'
$clientCsproj = Join-Path $ScriptRoot 'Client\SPT_Butter.Client.csproj'
$dotnetArgs = @('build', $clientCsproj, '-c', 'Release', '-p:SptDeploy=false')
if (-not [string]::IsNullOrWhiteSpace($SptPath)) {
    Write-Host "  Reference mode : Local SPT install ($SptPath)"
    $dotnetArgs += @('-p:SptUseLocalRefs=true', "-p:SptPath=$SptPath")
} elseif (Test-Path -LiteralPath (Join-Path $ScriptRoot 'References\Client\Assembly-CSharp.dll')) {
    Write-Host '  Reference mode : Offline References\Client snapshot'
    $dotnetArgs += @('-p:SptUseLocalRefs=false')
} else {
    Write-Host '  Reference mode : Public NuGet feeds (nuget.sp-tushonka.com + nuget.org)'
    $dotnetArgs += @('-p:SptUseLocalRefs=false')
}

$ErrorActionPreference = 'Continue'
$csOut = & $dotnetCmd.Source @dotnetArgs 2>&1
$rcCs = $LASTEXITCODE
$ErrorActionPreference = $prevEap
if ($rcCs -ne 0) {
    Write-Host ($csOut -join "`n")
    throw "dotnet build failed with exit code $rcCs"
}
Write-Host '  Managed C# plugin compiled (0 errors).' -ForegroundColor Green

# 5. Stage Clean Release Zip Layout
Write-Step 'Staging clean release archive...'
$clientDll = Join-Path $ScriptRoot 'bin\package\BepInEx\plugins\SPT_Butter\SPT_Butter.Client.dll'
if (-not (Test-Path -LiteralPath $clientDll)) {
    $clientDll = Join-Path $ScriptRoot 'Client\bin\Release\net10.0\SPT_Butter.Client.dll'
}
if (-not (Test-Path -LiteralPath $clientDll)) {
    throw "Built SPT_Butter.Client.dll not found."
}

$stageRoot = Join-Path $ScriptRoot 'Package'
$distRoot = Join-Path $ScriptRoot 'dist'
if (-not $SkipClean -and (Test-Path -LiteralPath $stageRoot)) {
    Remove-Item -LiteralPath $stageRoot -Recurse -Force
}
New-Item -ItemType Directory -Path $stageRoot -Force | Out-Null
New-Item -ItemType Directory -Path $distRoot -Force | Out-Null

$pluginStage = Join-Path $stageRoot 'BepInEx\plugins\SPT_Butter'
New-Item -ItemType Directory -Path $pluginStage -Force | Out-Null
Copy-Item -LiteralPath $clientDll -Destination (Join-Path $pluginStage 'SPT_Butter.Client.dll') -Force
Copy-Item -LiteralPath $nativeDll -Destination (Join-Path $pluginStage 'SPT_ButterNative.dll') -Force

$readmePath = Join-Path $ScriptRoot 'README.md'
$licensePath = Join-Path $ScriptRoot 'LICENSE'
if (Test-Path -LiteralPath $readmePath) { Copy-Item -LiteralPath $readmePath -Destination (Join-Path $pluginStage 'README.md') -Force }
if (Test-Path -LiteralPath $licensePath) { Copy-Item -LiteralPath $licensePath -Destination (Join-Path $pluginStage 'LICENSE') -Force }

$zipName = "SPT_Butter-v$version-$SptTag.zip"
$zipPath = Join-Path $distRoot $zipName
if (Test-Path -LiteralPath $zipPath) { Remove-Item -LiteralPath $zipPath -Force }

$hashLines = @()
foreach ($rel in @(
    'BepInEx/plugins/SPT_Butter/SPT_Butter.Client.dll',
    'BepInEx/plugins/SPT_Butter/SPT_ButterNative.dll',
    'BepInEx/plugins/SPT_Butter/README.md',
    'BepInEx/plugins/SPT_Butter/LICENSE'
)) {
    $fp = Join-Path $stageRoot ($rel -replace '/', '\')
    if (Test-Path -LiteralPath $fp) {
        $h = (Get-FileHash -LiteralPath $fp -Algorithm SHA256).Hash.ToLowerInvariant()
        $hashLines += "$h  $rel"
    }
}
$shaFileStage = Join-Path $pluginStage 'SHA256SUMS.txt'
[System.IO.File]::WriteAllText($shaFileStage, (($hashLines -join "`r`n") + "`r`n"), [System.Text.UTF8Encoding]::new($false))

Push-Location $stageRoot
try {
    $7z = Get-Command '7z' -ErrorAction SilentlyContinue
    if ($7z) {
        & $7z.Source a -tzip -mx=9 $zipPath 'BepInEx' | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "7z packaging failed with exit code $LASTEXITCODE" }
    } else {
        Compress-Archive -Path @('BepInEx') -DestinationPath $zipPath -CompressionLevel Optimal -Force
    }
} finally {
    Pop-Location
}

$zipHash = (Get-FileHash -LiteralPath $zipPath -Algorithm SHA256).Hash.ToLowerInvariant()
$distShaFile = Join-Path $distRoot 'SHA256SUMS.txt'
[System.IO.File]::WriteAllText($distShaFile, ((@("$zipHash  $zipName") + $hashLines -join "`r`n") + "`r`n"), [System.Text.UTF8Encoding]::new($false))

Write-Step 'Package verified!'
Write-Host "  Zip  : $zipPath ($([Math]::Round((Get-Item $zipPath).Length / 1KB, 2)) KB)" -ForegroundColor Green
Write-Host "  SHA  : $zipHash" -ForegroundColor Green
Get-Content $distShaFile
