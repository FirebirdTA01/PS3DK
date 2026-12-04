<#
.SYNOPSIS
  Build the PPU benchmark set against one installed SDK, for perf-ab run.ps1.

.DESCRIPTION
  Builds each benchmark sample from this checkout's samples/ with the given
  SDK's toolchain file, with the ps3dk-run hook linked in (the run hook is
  what lets run.ps1 launch it on the console and collect its output).
  Output goes to <OutRoot>\<Label>\build\<sample>\<sample>.self, plus
  build.tsv recording the SDK, its version stamp and each SELF's SHA-256.

  The same samples, the same flags, a different SDK: that is the A/B.
  A label is never reused; pick a new one for every build.

.EXAMPLE
  scripts\perf-ab\build.ps1 -Sdk $env:PS3DK -Label base-v0.32.0
  scripts\perf-ab\build.ps1 -Sdk C:\work\candidate\PS3DK -Label cand-lhs1
#>
param(
    [Parameter(Mandatory)] [string] $Sdk,     # an installed SDK root (has cmake\ and ppu\bin\)
    [Parameter(Mandatory)] [string] $Label,   # new directory name under OutRoot
    [string] $OutRoot = '',
    [string[]] $Samples = @('ppu-speed-probe', 'ppu-codegen-workload'),
    [ValidateSet('ilp32', 'lp64')] [string] $Abi = 'ilp32',
    [string] $Ninja = 'C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $OutRoot) { $OutRoot = Join-Path $repo '.local\perf-ab' }
$sdkRoot = (Resolve-Path $Sdk).Path
$tcName = if ($Abi -eq 'lp64') { 'ps3-ppu-toolchain-lp64.cmake' } else { 'ps3-ppu-toolchain.cmake' }
$tc = Join-Path $sdkRoot "cmake\$tcName"
if (-not (Test-Path $tc)) { throw "no toolchain file $tc - is $sdkRoot an installed SDK?" }
if (-not (Test-Path $Ninja)) { throw "no ninja at $Ninja (pass -Ninja)" }
$out = Join-Path $OutRoot $Label
if (Test-Path $out) { throw "exists: $out - every build gets a new label" }
New-Item -ItemType Directory -Force (Join-Path $out 'build') | Out-Null

$sampleDirs = @{
    'ppu-speed-probe'        = 'samples\toolchain\ppu-speed-probe'
    'ppu-codegen-workload'   = 'samples\toolchain\ppu-codegen-workload'
    'heterogeneous-workload' = 'samples\profiling\heterogeneous-workload'
}
$env:PS3DK = $sdkRoot; $env:PS3DEV = $sdkRoot; $env:PSL1GHT = $sdkRoot
$env:PATH = "$sdkRoot\bin;$sdkRoot\ppu\bin;$sdkRoot\spu\bin;$env:PATH"
$hookInject = Join-Path $repo 'tests\hardware\psgl-sample-boot\run-hook-inject.cmake'
$hookDir = Join-Path $repo 'tools\ps3dk-run'

$verFile = Join-Path $sdkRoot 'ppu\include\cell\sdk_version.h'
$ver = if (Test-Path $verFile) {
    ((Select-String -Path $verFile -Pattern 'PS3SDK_VERSION\s+"([^"]+)"').Matches | Select-Object -First 1).Groups[1].Value
} else { 'unknown' }
$commit = if (Test-Path $verFile) {
    ((Select-String -Path $verFile -Pattern 'PS3SDK_VERSION_COMMIT\s+"([^"]+)"').Matches | Select-Object -First 1).Groups[1].Value
} else { 'unknown' }
$tsv = Join-Path $out 'build.tsv'
"sample`tabi`tsdk`tsdk_version`tsdk_commit`tself_sha256`tstatus" | Out-File -Encoding utf8 $tsv

$failed = 0
foreach ($s in $Samples) {
    if (-not $sampleDirs.ContainsKey($s)) { throw "unknown sample $s (known: $($sampleDirs.Keys -join ', '))" }
    $src = Join-Path $repo $sampleDirs[$s]
    $b = Join-Path $out "build\$s"
    # cmake writes progress to stderr; keep it out of PowerShell's error stream.
    & cmd /c "cmake -S `"$src`" -B `"$b`" -G Ninja `"-DCMAKE_MAKE_PROGRAM=$Ninja`" `"-DCMAKE_TOOLCHAIN_FILE=$tc`" `"-DCMAKE_PROJECT_INCLUDE=$hookInject`" `"-DPS3DK_RUN_HOOK_DIR=$hookDir`" > `"$out\$s-configure.log`" 2>&1"
    $cfg = $LASTEXITCODE
    & cmd /c "cmake --build `"$b`" > `"$out\$s-build.log`" 2>&1"
    $bld = $LASTEXITCODE
    # ps3_add_self writes next to the sources or into the build dir, by version.
    $self = @((Join-Path $b "$s.self"), (Join-Path $src "$s.self")) | Where-Object { Test-Path $_ } | Select-Object -First 1
    if ($cfg -ne 0 -or $bld -ne 0 -or -not $self) {
        "$s`t$Abi`t$sdkRoot`t$ver`t$commit`t-`tFAIL(configure=$cfg build=$bld)" | Out-File -Append -Encoding utf8 $tsv
        Write-Output "$s FAILED (configure $cfg, build $bld) - see $out\$s-build.log"
        $failed++
        continue
    }
    if ($self -ne (Join-Path $b "$s.self")) { Copy-Item $self (Join-Path $b "$s.self") }
    $sha = (Get-FileHash (Join-Path $b "$s.self") -Algorithm SHA256).Hash.ToLower()
    "$s`t$Abi`t$sdkRoot`t$ver`t$commit`t$sha`tOK" | Out-File -Append -Encoding utf8 $tsv
    Write-Output "$s OK $($sha.Substring(0, 16))"
}
Write-Output "perf-ab build $Label : $($Samples.Count - $failed)/$($Samples.Count) built (SDK $ver $($commit.Substring(0, [Math]::Min(9, $commit.Length))))"
if ($failed) { exit 1 }
