# rpcs3-row-settings-test.ps1
# Tests per-row optional RPCS3 settings in scripts/run-regression-rpcs3.ps1
# using a fake RPCS3 executable (zero real RPCS3 launches):
#  1. Mixed manifest: rows without settings run without --config; rows with
#     settings get a private per-row copy of config/config.yml with ONLY the
#     named settings changed, passed via --config on both warm-up and judged
#     boots; shared config/config.yml is byte-identical before and after;
#     regression-rpcs3.csv records rpcs3_settings for every row.
#  2. Section scoping (Audio.Renderer vs Video.Renderer) and nested keys
#     (Video.Vulkan.Use Re-BAR for GPU uploads).
#  3. Failure cases that must stop BEFORE RPCS3 starts (0 invocations, exit 1,
#     lock released, shared config untouched): unknown key, unknown section,
#     wrong key case, malformed syntax, duplicate key, invalid boolean/integer
#     value, and missing base config/config.yml.
#  4. Legacy 6-column manifest without config/config.yml runs unchanged.
#  5. Checked-in tests/regression/manifest.txt has the expected 14 configured
#     rows (10 psgl-teardown + 2 psgl-readpixels-fullsize + 2 dbgfont-scene).

$ErrorActionPreference = "Continue"

function Fail($msg) {
    [Console]::Error.WriteLine("FAIL: $msg")
    exit 1
}

function Assert-Equal($actual, $expected, $msg) {
    if ($actual -cne $expected) {
        Fail "$msg (expected '$expected', got '$actual')"
    }
}

function Assert-True($cond, $msg) {
    if (-not $cond) { Fail $msg }
}

$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$Harness = Join-Path $RepoRoot "scripts\run-regression-rpcs3.ps1"
$RealManifest = Join-Path $RepoRoot "tests\regression\manifest.txt"
$TestDir = Join-Path $env:TEMP ("rpcs3_row_settings_test_" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $TestDir | Out-Null

try {
    # Build a small fake RPCS3 executable that logs every invocation's argv,
    # verifies any --config file exists on disk, and writes RPCS3.log + TTY.log.
    $emu = Join-Path $TestDir "emu"
    $emuCfgDir = Join-Path $emu "config"
    $emuLogDir = Join-Path $emu "log"
    New-Item -ItemType Directory -Force -Path $emuCfgDir, $emuLogDir | Out-Null

    $fakeExe = Join-Path $emu "fake_rpcs3.exe"
    $fakeSrc = @'
using System;
using System.IO;

public class FakeRpcs3 {
    public static int Main(string[] args) {
        string exeDir = AppDomain.CurrentDomain.BaseDirectory;
        string invPath = Path.Combine(exeDir, "invocations.tsv");
        File.AppendAllText(invPath, string.Join("\t", args) + Environment.NewLine);

        for (int i = 0; i < args.Length; i++) {
            if (args[i] == "--config") {
                if (i + 1 >= args.Length || !File.Exists(args[i + 1])) {
                    return 99;
                }
            }
        }

        string logDir = Path.Combine(exeDir, "log");
        Directory.CreateDirectory(logDir);
        string fixture = args[args.Length - 1] + ".log";
        File.WriteAllText(Path.Combine(logDir, "RPCS3.log"),
            File.Exists(fixture) ? File.ReadAllText(fixture) : "fake rpcs3 boot ok\n");
        File.WriteAllText(Path.Combine(logDir, "TTY.log"), "FAKE_ROW_OK\n");
        return 0;
    }
}
'@
    Add-Type -TypeDefinition $fakeSrc -OutputAssembly $fakeExe -OutputType ConsoleApplication

    # Shared base config.yml mirroring RPCS3's structure (including duplicate
    # key name Renderer under Audio vs Video, and nested Vulkan map).
    $baseCfg = Join-Path $emuCfgDir "config.yml"
    $baseCfgText = @(
        "Audio:"
        "  Master Volume: 100"
        "  Renderer: Cubeb"
        "Core:"
        "  PPU Threads: 2"
        "Log:"
        "  {}"
        "Video:"
        "  Driver Recovery Timeout: 1000000"
        "  Read Color Buffers: false"
        "  Renderer: Vulkan"
        "  Vulkan:"
        "    Adapter: FakeGPU"
        "    Use Re-BAR for GPU uploads: true"
        "  Write Color Buffers: false"
        "  Write Depth Buffer: false"
        ""
    ) -join "`n"
    [System.IO.File]::WriteAllText($baseCfg, $baseCfgText, [System.Text.UTF8Encoding]::new($false))
    $baseCfgHash = (Get-FileHash -Algorithm SHA256 -LiteralPath $baseCfg).Hash

    # Dummy SELF files inside a temp RepoRoot mirror (uses real claim/release scripts).
    $mockRepo = Join-Path $TestDir "repo"
    New-Item -ItemType Directory -Force -Path (Join-Path $mockRepo "scripts"), (Join-Path $mockRepo "selfs") | Out-Null
    Copy-Item (Join-Path $RepoRoot "scripts\rpcs3-claim.ps1") (Join-Path $mockRepo "scripts\rpcs3-claim.ps1") -Force
    Copy-Item (Join-Path $RepoRoot "scripts\rpcs3-release.ps1") (Join-Path $mockRepo "scripts\rpcs3-release.ps1") -Force
    foreach ($s in @("plain1.self", "timeout1.self", "wcb1.self", "both1.self", "plain2.self", "scoped1.self")) {
        [System.IO.File]::WriteAllText((Join-Path $mockRepo "selfs\$s"), "dummy self $s")
    }

    $invFile = Join-Path $emu "invocations.tsv"

    function Run-Harness($manifestPath, $runName, $rpcs3ExePath = $fakeExe) {
        if (Test-Path -LiteralPath $invFile) { Remove-Item -LiteralPath $invFile -Force }
        $resDir = Join-Path $TestDir "res-$runName"
        $lockPath = Join-Path $TestDir "lock-$runName.json"
        $out = & powershell.exe -NoProfile -ExecutionPolicy Bypass -File $Harness `
            -RepoRoot $mockRepo -Rpcs3Path $rpcs3ExePath -Manifest $manifestPath -ResultsRoot $resDir `
            -LockPath $lockPath -Owner "row-settings-test@$env:COMPUTERNAME" `
            -TargetProcessName ([System.IO.Path]::GetFileNameWithoutExtension($rpcs3ExePath)) 2>&1
        $rc = $LASTEXITCODE
        $inv = @()
        if (Test-Path -LiteralPath $invFile) {
            $inv = @(Get-Content -LiteralPath $invFile | Where-Object { $_.Length -gt 0 })
        }
        return [pscustomobject]@{
            ExitCode = $rc
            Output = ($out | Out-String)
            ResultsDir = $resDir
            LockPath = $lockPath
            Invocations = $inv
        }
    }

    function Get-LineDiffCount($pathA, $pathB) {
        $a = [System.IO.File]::ReadAllText($pathA).Replace("`r`n", "`n") -split "`n"
        $b = [System.IO.File]::ReadAllText($pathB).Replace("`r`n", "`n") -split "`n"
        Assert-Equal $a.Count $b.Count "config line count must match base config"
        $diffs = @()
        for ($i = 0; $i -lt $a.Count; $i++) {
            if ($a[$i] -cne $b[$i]) {
                $diffs += [pscustomobject]@{ Line = $i + 1; Base = $a[$i]; Private = $b[$i] }
            }
        }
        return ,$diffs
    }

    # =========================================================================
    # TEST 1: Mixed manifest (plain, timeout, WCB, multi-setting, dash plain)
    # =========================================================================
    $m1 = Join-Path $TestDir "manifest-mixed.txt"
    @"
name,relative_self,timeout_seconds,expected_state,required_tty_regex,forbidden_tty_regex,rpcs3_settings
row_plain1,selfs/plain1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS
row_timeout,selfs/timeout1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS,Video.Driver Recovery Timeout=5000000
row_wcb,selfs/wcb1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS,Video.Write Color Buffers=true
row_both,selfs/both1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS,Video.Driver Recovery Timeout=5000000;Video.Write Color Buffers=true
row_plain2,selfs/plain2.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS,-
"@ | Set-Content -Encoding ascii $m1

    $r1 = Run-Harness $m1 "mixed"
    Assert-Equal $r1.ExitCode 0 "Test 1: mixed manifest must exit 0. Output:`n$($r1.Output)"
    Assert-True (-not (Test-Path -LiteralPath $r1.LockPath)) "Test 1: lock must be released"
    Assert-Equal ((Get-FileHash -Algorithm SHA256 -LiteralPath $baseCfg).Hash) $baseCfgHash "Test 1: shared config.yml must be byte-identical"

    # Each row had cold cache -> 2 invocations (warm-up + judged) = 10 total.
    Assert-Equal $r1.Invocations.Count 10 "Test 1: expected 10 fake RPCS3 invocations (5 rows x warm+judged)"

    # Plain rows (invocations 0,1 and 8,9): exact --no-gui <self>, NO --config.
    foreach ($idx in @(0, 1)) {
        $argv = $r1.Invocations[$idx] -split "`t"
        Assert-Equal $argv.Count 2 "Test 1: plain1 invocation $idx must have 2 args"
        Assert-Equal $argv[0] "--no-gui" "Test 1: plain1 arg0"
        Assert-Equal $argv[1] (Join-Path $mockRepo "selfs\plain1.self") "Test 1: plain1 arg1"
    }
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $r1.ResultsDir "row_plain1\rpcs3-config.yml"))) "Test 1: plain1 must not create private config"

    foreach ($idx in @(8, 9)) {
        $argv = $r1.Invocations[$idx] -split "`t"
        Assert-Equal $argv.Count 2 "Test 1: plain2 invocation $idx must have 2 args"
        Assert-Equal $argv[0] "--no-gui" "Test 1: plain2 arg0"
    }
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $r1.ResultsDir "row_plain2\rpcs3-config.yml"))) "Test 1: plain2 must not create private config"

    # Configured rows: --config <rowDir>\rpcs3-config.yml --no-gui <self> on BOTH warm-up & judged.
    $timeoutCfg = Join-Path $r1.ResultsDir "row_timeout\rpcs3-config.yml"
    foreach ($idx in @(2, 3)) {
        $argv = $r1.Invocations[$idx] -split "`t"
        Assert-Equal $argv.Count 4 "Test 1: timeout invocation $idx must have 4 args"
        Assert-Equal $argv[0] "--config" "Test 1: timeout arg0"
        Assert-Equal $argv[1] $timeoutCfg "Test 1: timeout arg1"
        Assert-Equal $argv[2] "--no-gui" "Test 1: timeout arg2"
    }
    $dTimeout = Get-LineDiffCount $baseCfg $timeoutCfg
    Assert-Equal $dTimeout.Count 1 "Test 1: row_timeout private config must differ in exactly 1 line"
    Assert-Equal $dTimeout[0].Private "  Driver Recovery Timeout: 5000000" "Test 1: row_timeout line content"

    $wcbCfg = Join-Path $r1.ResultsDir "row_wcb\rpcs3-config.yml"
    foreach ($idx in @(4, 5)) {
        $argv = $r1.Invocations[$idx] -split "`t"
        Assert-Equal $argv[0] "--config" "Test 1: wcb arg0"
        Assert-Equal $argv[1] $wcbCfg "Test 1: wcb arg1"
    }
    $dWcb = Get-LineDiffCount $baseCfg $wcbCfg
    Assert-Equal $dWcb.Count 1 "Test 1: row_wcb private config must differ in exactly 1 line"
    Assert-Equal $dWcb[0].Private "  Write Color Buffers: true" "Test 1: row_wcb line content"

    $bothCfg = Join-Path $r1.ResultsDir "row_both\rpcs3-config.yml"
    foreach ($idx in @(6, 7)) {
        $argv = $r1.Invocations[$idx] -split "`t"
        Assert-Equal $argv[0] "--config" "Test 1: both arg0"
        Assert-Equal $argv[1] $bothCfg "Test 1: both arg1"
    }
    $dBoth = Get-LineDiffCount $baseCfg $bothCfg
    Assert-Equal $dBoth.Count 2 "Test 1: row_both private config must differ in exactly 2 lines"
    Assert-Equal $dBoth[0].Private "  Driver Recovery Timeout: 5000000" "Test 1: row_both line 1"
    Assert-Equal $dBoth[1].Private "  Write Color Buffers: true" "Test 1: row_both line 2"

    # CSV records rpcs3_settings for every row.
    $csvRows = @(Import-Csv -LiteralPath (Join-Path $r1.ResultsDir "regression-rpcs3.csv"))
    Assert-Equal $csvRows.Count 5 "Test 1: CSV must have 5 rows"
    Assert-Equal $csvRows[0].rpcs3_settings "" "Test 1: CSV plain1 settings"
    Assert-Equal $csvRows[1].rpcs3_settings "Video.Driver Recovery Timeout=5000000" "Test 1: CSV timeout settings"
    Assert-Equal $csvRows[2].rpcs3_settings "Video.Write Color Buffers=true" "Test 1: CSV wcb settings"
    Assert-Equal $csvRows[3].rpcs3_settings "Video.Driver Recovery Timeout=5000000;Video.Write Color Buffers=true" "Test 1: CSV both settings"
    Assert-Equal $csvRows[4].rpcs3_settings "" "Test 1: CSV plain2 settings"
    Write-Host "PASS [1] mixed manifest, private per-row configs, shared config untouched, CSV records settings"

    # =========================================================================
    # TEST 2: Section scoping (Video.Renderer vs Audio.Renderer) & nested keys
    # =========================================================================
    $m2 = Join-Path $TestDir "manifest-scoped.txt"
    @"
name,relative_self,timeout_seconds,expected_state,required_tty_regex,forbidden_tty_regex,rpcs3_settings
row_scoped,selfs/scoped1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS,Video.Renderer=OpenGL;Video.Vulkan.Use Re-BAR for GPU uploads=false
"@ | Set-Content -Encoding ascii $m2

    $r2 = Run-Harness $m2 "scoped"
    Assert-Equal $r2.ExitCode 0 "Test 2: scoped manifest must exit 0. Output:`n$($r2.Output)"
    $scopedCfg = Join-Path $r2.ResultsDir "row_scoped\rpcs3-config.yml"
    $dScoped = Get-LineDiffCount $baseCfg $scopedCfg
    Assert-Equal $dScoped.Count 2 "Test 2: scoped config must differ in exactly 2 lines"
    Assert-Equal $dScoped[0].Base "  Renderer: Vulkan" "Test 2: only Video.Renderer changed (not Audio.Renderer)"
    Assert-Equal $dScoped[0].Private "  Renderer: OpenGL" "Test 2: Video.Renderer value"
    Assert-Equal $dScoped[1].Private "    Use Re-BAR for GPU uploads: false" "Test 2: nested Vulkan key value"
    Assert-Equal ((Get-FileHash -Algorithm SHA256 -LiteralPath $baseCfg).Hash) $baseCfgHash "Test 2: shared config.yml untouched"
    Write-Host "PASS [2] section scoping and nested key override"

    # =========================================================================
    # TEST 3: Failure cases must stop BEFORE RPCS3 starts (0 invocations)
    # =========================================================================
    $failCases = @(
        @{ Name = "unknown-key"; Setting = "Video.No Such Setting=true"; Pattern = "unknown RPCS3 setting 'Video\.No Such Setting'" }
        @{ Name = "unknown-section"; Setting = "NoSuchSection.Write Color Buffers=true"; Pattern = "unknown RPCS3 setting 'NoSuchSection\.Write Color Buffers'" }
        @{ Name = "wrong-case"; Setting = "video.write color buffers=true"; Pattern = "unknown RPCS3 setting 'video\.write color buffers'" }
        @{ Name = "section-header-as-key"; Setting = "Video.Vulkan=true"; Pattern = "unknown RPCS3 setting 'Video\.Vulkan'" }
        @{ Name = "missing-equals"; Setting = "Video.Write Color Buffers"; Pattern = "malformed RPCS3 setting" }
        @{ Name = "missing-section"; Setting = "Write Color Buffers=true"; Pattern = "malformed RPCS3 setting name" }
        @{ Name = "empty-entry"; Setting = "Video.Write Color Buffers=true;"; Pattern = "malformed RPCS3 setting entry" }
        @{ Name = "duplicate-key"; Setting = "Video.Write Color Buffers=true;Video.Write Color Buffers=false"; Pattern = "duplicate RPCS3 setting" }
        @{ Name = "bad-bool"; Setting = "Video.Write Color Buffers=maybe"; Pattern = "invalid boolean value" }
        @{ Name = "bad-int"; Setting = "Video.Driver Recovery Timeout=five"; Pattern = "invalid integer value" }
    )

    foreach ($fc in $failCases) {
        $mf = Join-Path $TestDir "manifest-fail-$($fc.Name).txt"
        # Put a VALID plain row BEFORE the invalid row to prove preflight stops
        # before ANY RPCS3 process is launched (not even row 1).
        @"
name,relative_self,timeout_seconds,expected_state,required_tty_regex,forbidden_tty_regex,rpcs3_settings
row_valid_first,selfs/plain1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS
row_bad,selfs/wcb1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS,$($fc.Setting)
"@ | Set-Content -Encoding ascii $mf

        $rf = Run-Harness $mf "fail-$($fc.Name)"
        Assert-Equal $rf.ExitCode 1 "Test 3 ($($fc.Name)): must exit 1"
        Assert-Equal $rf.Invocations.Count 0 "Test 3 ($($fc.Name)): must NOT launch RPCS3 (0 invocations)"
        Assert-True (-not (Test-Path -LiteralPath $rf.LockPath)) "Test 3 ($($fc.Name)): lock must be released"
        Assert-True ($rf.Output -match $fc.Pattern) "Test 3 ($($fc.Name)): output must match '$($fc.Pattern)', got:`n$($rf.Output)"
        Assert-Equal ((Get-FileHash -Algorithm SHA256 -LiteralPath $baseCfg).Hash) $baseCfgHash "Test 3 ($($fc.Name)): shared config untouched"
    }
    Write-Host "PASS [3] all $($failCases.Count) invalid/unknown setting failure cases stop before RPCS3 starts"

    # =========================================================================
    # TEST 4: Missing base config/config.yml when a row requests settings
    # =========================================================================
    $emuNoCfg = Join-Path $TestDir "emu-nocfg"
    New-Item -ItemType Directory -Force -Path (Join-Path $emuNoCfg "log") | Out-Null
    $fakeNoCfg = Join-Path $emuNoCfg "fake_rpcs3_nocfg.exe"
    Copy-Item -LiteralPath $fakeExe -Destination $fakeNoCfg -Force

    $mNoCfg = Join-Path $TestDir "manifest-nocfg.txt"
    @"
name,relative_self,timeout_seconds,expected_state,required_tty_regex,forbidden_tty_regex,rpcs3_settings
row_wcb,selfs/wcb1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS,Video.Write Color Buffers=true
"@ | Set-Content -Encoding ascii $mNoCfg

    $rNoCfg = Run-Harness $mNoCfg "nocfg" $fakeNoCfg
    Assert-Equal $rNoCfg.ExitCode 1 "Test 4: missing base config must exit 1"
    Assert-True (-not (Test-Path -LiteralPath (Join-Path $emuNoCfg "invocations.tsv"))) "Test 4: must NOT launch RPCS3 when base config is missing"
    Assert-True ($rNoCfg.Output -match "missing base RPCS3 config file") "Test 4: must report missing base config"
    Assert-True (-not (Test-Path -LiteralPath $rNoCfg.LockPath)) "Test 4: lock must be released"
    Write-Host "PASS [4] missing base config stops before RPCS3 starts"

    # =========================================================================
    # TEST 5: Legacy 6-column manifest without config/config.yml runs unchanged
    # =========================================================================
    $mLegacy = Join-Path $TestDir "manifest-legacy.txt"
    @"
name,relative_self,timeout_seconds,expected_state,required_tty_regex,forbidden_tty_regex
row_legacy,selfs/plain1.self,10,RAN-CLEAN,FAKE_ROW_OK,ENOSYS
"@ | Set-Content -Encoding ascii $mLegacy

    $rLeg = Run-Harness $mLegacy "legacy" $fakeNoCfg
    Assert-Equal $rLeg.ExitCode 0 "Test 5: legacy 6-column manifest must exit 0. Output:`n$($rLeg.Output)"
    $legInv = @(Get-Content -LiteralPath (Join-Path $emuNoCfg "invocations.tsv"))
    Assert-Equal $legInv.Count 2 "Test 5: legacy row runs warm-up + judged"
    Assert-Equal ($legInv[0] -split "`t")[0] "--no-gui" "Test 5: legacy row passes no --config"
    $legCsv = @(Import-Csv -LiteralPath (Join-Path $rLeg.ResultsDir "regression-rpcs3.csv"))
    Assert-Equal $legCsv[0].rpcs3_settings "" "Test 5: legacy CSV rpcs3_settings is empty"
    Write-Host "PASS [5] legacy 6-column manifest runs unchanged without config/config.yml"

    # =========================================================================
    # TEST 6: Checked-in tests/regression/manifest.txt pins the 14 rows
    # =========================================================================
    $realRows = @(Get-Content -LiteralPath $RealManifest | Where-Object { $_ -notmatch '^\s*(#|$)' } | ConvertFrom-Csv)
    $withSettings = @($realRows | Where-Object { $_.PSObject.Properties['rpcs3_settings'] -and -not [string]::IsNullOrWhiteSpace($_.rpcs3_settings) })
    Assert-Equal $withSettings.Count 14 "Test 6: checked-in manifest must have exactly 14 rows with rpcs3_settings"
    $teardownRows = @($withSettings | Where-Object { $_.name -like "psgl-teardown-*" -and $_.rpcs3_settings -ceq "Video.Driver Recovery Timeout=5000000" })
    $readpixRows = @($withSettings | Where-Object { $_.name -like "psgl-readpixels-fullsize-*" -and $_.rpcs3_settings -ceq "Video.Write Color Buffers=true" })
    Assert-Equal $teardownRows.Count 10 "Test 6: expected 10 psgl-teardown rows with Driver Recovery Timeout=5000000"
    Assert-Equal $readpixRows.Count 2 "Test 6: expected 2 psgl-readpixels-fullsize rows with Write Color Buffers=true"
    $sceneSettings = "Video.Write Color Buffers=true;Video.Shader Mode=Legacy Recompiler (single-threaded)"
    foreach ($sceneName in "dbgfont-scene-ilp32", "dbgfont-scene-lp64") {
        $sceneRows = @($withSettings | Where-Object { $_.name -ceq $sceneName -and $_.rpcs3_settings -ceq $sceneSettings })
        Assert-Equal $sceneRows.Count 1 "Test 6: expected exactly one $sceneName row with $sceneSettings"
    }
    Write-Host "PASS [6] checked-in manifest pins the 14 rows (10 psgl-teardown + 2 psgl-readpixels-fullsize + 2 dbgfont-scene)"

    # Log fixtures beside the dummy SELF exercise the runner and its CSV verdict.
    $fixture = Join-Path $mockRepo "selfs\plain1.self.log"
    $cases = @(
        @{ Name = "callback"; Hit = 0; Line = "cellDmuxPamf: _CellDmuxCoreOpOpen(notifyFatalErr=*0xd0010b30)" }
        @{ Name = "codec"; Hit = 0; Line = "SYS: 'cellAdecOpen' failed with 0x80610001 : CELL_ADEC_ERROR_FATAL [1]" }
        @{ Name = "spu"; Hit = 1; Line = "$([char]0xb7)F 0:00:03.259155 {SPU[0x0003600] Thread (g16) [0x3fa50]} SIG: Thread terminated due to fatal error: Unknown STOP code: 0x2100 (op=0x2100, Out_MBox=empty)" }
        @{ Name = "message"; Hit = 1; Line = "Fatal error: Emulation stopped" }
    )
    # Read the boot sweep's literal pattern without starting its desktop sweep.
    $boot = Join-Path $RepoRoot "scripts\boot-sweep.ps1"
    $ast = [Management.Automation.Language.Parser]::ParseFile($boot, [ref]$null, [ref]$null)
    $assignment = $ast.Find({
        param($node)
        $node -is [Management.Automation.Language.AssignmentStatementAst] -and $node.Left.Extent.Text -eq '$pat'
    }, $true)
    $pattern = $assignment.Right.Expression.Value
    Assert-True ($pattern -is [string] -and $pattern.Length -gt 0) "Test 7: boot sweep log pattern"
    $badLogs = @()
    foreach ($case in $cases) {
        $hits = @($case.Line | Select-String -Pattern $pattern)
        Write-Host "Boot $($case.Name): expected $($case.Hit), got $($hits.Count)"
        if ($hits.Count -ne $case.Hit) { $badLogs += "boot-$($case.Name)" }
    }
    Assert-Equal $badLogs.Count 0 "Test 7: wrong boot sweep verdict for $($badLogs -join ', ')"
    foreach ($case in $cases) {
        [IO.File]::WriteAllText($fixture, $case.Line)
        $run = Run-Harness $mLegacy "log-$($case.Name)"
        $result = @(Import-Csv -LiteralPath (Join-Path $run.ResultsDir "regression-rpcs3.csv"))
        Assert-Equal $result.Count 1 "Test 7: $($case.Name) result count"
        $row = $result[0]
        Write-Host "Log $($case.Name): expected $($case.Hit), got $($row.fatal_hits), exit $($run.ExitCode)"
        if ($row.guest -ne "PASS" -or $row.fatal_hits -ne "$($case.Hit)" -or $run.ExitCode -ne $case.Hit -or
            ($case.Hit -and -not $row.first_fatal.EndsWith($case.Line.TrimStart([char]0xb7)))) {
            $badLogs += $case.Name
        }
    }
    Assert-Equal $badLogs.Count 0 "Test 7: wrong fatal log verdict for $($badLogs -join ', ')"
    Write-Host "PASS [7] callback names and error codes are not fatal log messages"

    Write-Host "rpcs3-row-settings-test: PASS"
    exit 0
} finally {
    Remove-Item -Recurse -Force $TestDir -ErrorAction SilentlyContinue
}
