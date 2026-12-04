<#
.SYNOPSIS
  Run two perf-ab builds on the console, interleaved, for perf-ab report.py.

.DESCRIPTION
  For each round, runs every sample of build A and build B through
  ps3dk-run, alternating the order (odd rounds A first, even rounds B
  first) so drift over time lands on both sides.  Each run's stdout,
  stderr and outcome go to <OutRoot>\runs\<RunName>\r<round>-<label>-<sample>\,
  with ledger.tsv listing every run.

  Pass the same label as A and B for an A/A run: the spread it reports is
  the noise floor to judge a real A/B against.

  Stops at once if a run times out or the console stops answering (ps3dk-run
  status 124, 125 or 126): check the console before going on.

.EXAMPLE
  scripts\perf-ab\run.ps1 -A base-v0.32.0 -B cand-lhs1 -RunName lhs1-r5 -Rounds 5 -CallbackHost 192.168.1.155
#>
param(
    [Parameter(Mandatory)] [string] $A,
    [Parameter(Mandatory)] [string] $B,
    [Parameter(Mandatory)] [string] $RunName,   # new directory name under <OutRoot>\runs
    [int] $Rounds = 5,
    [string[]] $Samples = @('ppu-speed-probe', 'ppu-codegen-workload'),
    [string] $Console = '192.168.1.41',
    [string] $CallbackHost = '',                 # this PC's address as the console sees it
    [string] $Tool = '',                         # ps3dk-run.exe (needs inbound firewall access)
    [string] $OutRoot = ''
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not $OutRoot) { $OutRoot = Join-Path $repo '.local\perf-ab' }
if (-not $Tool) { $Tool = Join-Path $env:PS3DK 'bin\ps3dk-run.exe' }
if (-not (Test-Path $Tool)) { throw "no ps3dk-run at $Tool (pass -Tool)" }
$timeouts = @{ 'ppu-speed-probe' = 300; 'ppu-codegen-workload' = 240; 'heterogeneous-workload' = 150 }
foreach ($v in @($A, $B) | Select-Object -Unique) {
    foreach ($s in $Samples) {
        $self = Join-Path $OutRoot "$v\build\$s\$s.self"
        if (-not (Test-Path $self)) { throw "missing $self - build it with build.ps1 -Label $v" }
    }
}
$ev = Join-Path $OutRoot "runs\$RunName"
if (Test-Path $ev) { throw "exists: $ev - every run gets a new name" }
New-Item -ItemType Directory -Force $ev | Out-Null
"A`t$A`nB`t$B`nrounds`t$Rounds`nconsole`t$Console`nstarted`t$((Get-Date).ToString('s'))" | Out-File -Encoding utf8 (Join-Path $ev 'run.tsv')
$ledger = Join-Path $ev 'ledger.tsv'
"round`tlabel`tside`tsample`tstatus`tseconds`tself_sha16" | Out-File -Encoding utf8 $ledger

$ErrorActionPreference = 'Continue'   # native stderr must not end the run (PowerShell 5.1)
for ($r = 1; $r -le $Rounds; $r++) {
    $order = if ($r % 2) { @(@('A', $A), @('B', $B)) } else { @(@('B', $B), @('A', $A)) }
    foreach ($pair in $order) {
        $side, $v = $pair
        foreach ($s in $Samples) {
            $self = Join-Path $OutRoot "$v\build\$s\$s.self"
            $sha = (Get-FileHash $self -Algorithm SHA256).Hash.Substring(0, 16).ToLower()
            $d = Join-Path $ev "r$r-$side-$s"
            New-Item -ItemType Directory $d | Out-Null
            $cb = if ($CallbackHost) { "--callback-host $CallbackHost" } else { '' }
            $t0 = Get-Date
            & cmd /c "`"$Tool`" $Console `"$self`" $cb --timeout $($timeouts[$s]) --outcome-json `"$d\outcome.json`" > `"$d\stdout.txt`" 2> `"$d\stderr.txt`""
            $st = $LASTEXITCODE
            $secs = [int]((Get-Date) - $t0).TotalSeconds
            "$r`t$v`t$side`t$s`t$st`t$secs`t$sha" | Out-File -Append -Encoding utf8 $ledger
            Write-Output "r$r $side ($v) $s status=$st ${secs}s"
            if ($st -eq 124 -or $st -eq 125 -or $st -eq 126) {
                Write-Output "STOP: status $st - check the console before continuing"
                exit 1
            }
        }
    }
}
Write-Output "perf-ab run $RunName done: python scripts\perf-ab\report.py `"$ev`""
