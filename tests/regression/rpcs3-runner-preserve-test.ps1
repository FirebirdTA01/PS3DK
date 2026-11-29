# rpcs3-runner-preserve-test.ps1
# Before a run, scripts/run-regression-rpcs3.ps1 preserves the live RPCS3 logs it is
# about to overwrite.  It must copy the top-level files of RPCS3/log (RPCS3.log,
# TTY.log, ...) and NOT the log directory's subfolders, where old preserved-*
# history accumulates (about 540 MB on the shared machine; card t_1a09cbd9).
#
# Runs the harness with -WhatIf against a dummy rpcs3.exe in a temp tree (no real
# RPCS3 launch), then checks the preserved copy.  A red control runs the same
# check against a copy of the harness with the old whole-directory copy restored
# and requires the check to fail there.

$ErrorActionPreference = "Continue"

function Fail($msg) { [Console]::Error.WriteLine("FAIL: $msg"); exit 1 }

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$Harness = Join-Path $RepoRoot "scripts\run-regression-rpcs3.ps1"
$TestDir = Join-Path $env:TEMP ("runner_preserve_test_" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $TestDir | Out-Null

try {
    # A fake RPCS3 install: the harness derives the log dir from -Rpcs3Path.
    $emu = Join-Path $TestDir "emu"
    $log = Join-Path $emu "log"
    $old = Join-Path $log "preserved-20260101-000000"
    New-Item -ItemType Directory -Force -Path $old | Out-Null
    $dummy = Join-Path $emu "dummy_rpcs3.exe"
    Copy-Item "$env:SystemRoot\System32\timeout.exe" $dummy -Force
    Set-Content -Encoding ascii (Join-Path $log "RPCS3.log") "live rpcs3 log"
    Set-Content -Encoding ascii (Join-Path $log "TTY.log") "live tty log"
    # The old history: one 4 MiB file the preserve step must not copy.
    $fs = [IO.File]::Create((Join-Path $old "RPCS3.log")); $fs.SetLength(4MB); $fs.Close()

    $manifest = Join-Path $TestDir "manifest.txt"
    @"
name,relative_self,timeout_seconds,expected_state,required_tty_regex,forbidden_tty_regex
row_a,scripts/run-regression-rpcs3.ps1,10,RAN-CLEAN,-,-
"@ | Set-Content -Encoding ascii $manifest

    # check HARNESS NAME: run HARNESS with -WhatIf; return $null when the preserved
    # copy holds exactly the two live files and no subfolder, else the reason.
    function Test-Preserve($harnessPath, $name) {
        $res = Join-Path $TestDir "res-$name"
        $lock = Join-Path $TestDir "lock-$name.json"
        $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $harnessPath `
            -RepoRoot $RepoRoot -Rpcs3Path $dummy -Manifest $manifest -ResultsRoot $res `
            -LockPath $lock -Owner "preserve-test@$env:COMPUTERNAME" -TargetProcessName "dummy_rpcs3" -WhatIf 2>&1
        if ($LASTEXITCODE -ne 0) { return "harness exit $LASTEXITCODE`n$($out -join "`n")" }
        if (Test-Path $lock) { return "harness left its lock behind" }
        $pres = @(Get-ChildItem $res -Directory -Filter "preserved-before-run-*")
        if ($pres.Count -ne 1) { return "expected 1 preserved-before-run-* dir, found $($pres.Count)" }
        $files = @(Get-ChildItem $pres[0].FullName -Recurse -File)
        $dirs = @(Get-ChildItem $pres[0].FullName -Recurse -Directory)
        $names = ($files | ForEach-Object Name | Sort-Object) -join ","
        if ($names -ne "RPCS3.log,TTY.log") { return "preserved files '$names', want 'RPCS3.log,TTY.log'" }
        if ($dirs.Count -ne 0) { return "preserved $($dirs.Count) subfolder(s); the old history must not be copied" }
        $bytes = ($files | Measure-Object Length -Sum).Sum
        if ($bytes -gt 1KB) { return "preserved $bytes bytes, want the two small live logs only" }
        if ((Get-Content (Join-Path $pres[0].FullName "TTY.log")) -ne "live tty log") { return "TTY.log content not preserved" }
        return $null
    }

    $r = Test-Preserve $Harness "fixed"
    if ($r) { Fail "harness: $r" }
    Write-Host "PASS harness preserves only the live top-level logs"

    # Red control: restore the whole-directory copy in a temp copy of the harness.
    $text = Get-Content -Raw $Harness
    $pattern = '(?s)New-Item -ItemType Directory -Force -Path \$preserveDir \| Out-Null\s+Get-ChildItem -LiteralPath \$logDir -File -Force \|\s+Copy-Item -Destination \$preserveDir -Force'
    if ($text -notmatch $pattern) { Fail "red control: the preserve block was not found in the harness" }
    $redText = [regex]::Replace($text, $pattern, 'Copy-Item -LiteralPath $logDir -Destination $preserveDir -Recurse -Force')
    # The copy lives in the temp tree; -RepoRoot still points the harness at the
    # real claim/release scripts.
    $red = Join-Path $TestDir "run-regression-rpcs3.red.ps1"
    Set-Content -Encoding utf8 $red $redText
    $r = Test-Preserve $red "red"
    if (-not $r) { Fail "red control: the whole-directory copy passed the check" }
    Write-Host "PASS red control (whole-directory copy) is refused: $($r.Split("`n")[0])"
    Write-Host "rpcs3-runner-preserve-test: PASS"
    exit 0
} finally {
    Remove-Item -Recurse -Force $TestDir -ErrorAction SilentlyContinue
}
