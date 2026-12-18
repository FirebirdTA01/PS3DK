param(
    [Parameter(Mandatory = $true)]
    [string]$SdkRoot,
    [string]$RepoRoot = "",
    [string]$Manifest = "",
    [string]$BuildRoot = "",
    [string]$Generator = "Ninja"
)

$ErrorActionPreference = "Stop"

function Invoke-Checked {
    param([string]$FilePath, [string[]]$Arguments)
    # The exit code decides, not stderr: under "Stop", Windows PowerShell 5.1
    # turns every stderr line of a native tool (a CMake warning) into a
    # terminating error when the output is redirected, and the step "fails".
    $saved = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        & $FilePath @Arguments 2>&1 | ForEach-Object { Write-Host "$_" }
        $code = $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $saved
    }
    if ($code -ne 0) {
        throw "$FilePath failed with exit code $code"
    }
}

function Find-Ninja {
    $cmd = Get-Command ninja -ErrorAction SilentlyContinue
    if ($cmd) {
        return $cmd.Source
    }

    $candidates = @(
        "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe",
        "C:\Program Files\Microsoft Visual Studio\17\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe",
        "C:\Program Files (x86)\Microsoft Visual Studio\2019\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"
    )
    foreach ($path in $candidates) {
        if (Test-Path -LiteralPath $path) {
            return $path
        }
    }

    return $null
}

$SdkRoot = (Resolve-Path -LiteralPath $SdkRoot).Path
if (-not $RepoRoot) {
    $RepoRoot = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "..")).Path
}
$RepoRoot = (Resolve-Path -LiteralPath $RepoRoot).Path
if (-not $Manifest) {
    $Manifest = Join-Path $RepoRoot "tests\regression\manifest.txt"
}
if (-not $BuildRoot) {
    $BuildRoot = Join-Path $env:TEMP ("ps3-regression-build-" + (Get-Date -Format "yyyyMMdd-HHmmss"))
}

$toolchain = Join-Path $SdkRoot "cmake\ps3-ppu-toolchain.cmake"
if (-not (Test-Path -LiteralPath $toolchain)) {
    throw "missing package toolchain file: $toolchain"
}

New-Item -ItemType Directory -Force -Path $BuildRoot | Out-Null

$env:PS3DK = $SdkRoot
$env:PS3DEV = $SdkRoot
$env:PSL1GHT = $SdkRoot
$env:PATH = (Join-Path $SdkRoot "bin") + [System.IO.Path]::PathSeparator + $env:PATH

$cmakeMakeProgram = ""
if ($Generator -eq "Ninja") {
    $ninja = Find-Ninja
    if (-not $ninja) {
        throw "Ninja generator requested but ninja.exe is not on PATH and was not found in known Visual Studio locations. Install Ninja or pass -Generator for another CMake backend."
    }
    $cmakeMakeProgram = $ninja
}

$regressionRoot = Join-Path $RepoRoot "tests\regression"
# Lines starting with '#' are comments; strip them, and blank lines (which
# would become all-null phantom rows), before CSV parsing.
$rows = Get-Content -LiteralPath $Manifest | Where-Object { $_ -notmatch '^\s*(#|$)' } | ConvertFrom-Csv
$manifestByName = @{}
foreach ($row in $rows) {
    $manifestByName[$row.name] = $row.relative_self
}

$probeDirs = Get-ChildItem -LiteralPath $regressionRoot -Directory |
    Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName "CMakeLists.txt") } |
    Sort-Object Name

if ($probeDirs.Count -eq 0) {
    throw "no regression probes found under $regressionRoot"
}

$results = @()
foreach ($probe in $probeDirs) {
    $buildDir = Join-Path $BuildRoot $probe.Name
    New-Item -ItemType Directory -Force -Path $buildDir | Out-Null

    # The phase that runs decides which column fails; a phase that never ran
    # stays blank (a configure error can still write CMakeCache.txt).
    $configure = ""
    $build = ""
    $phase = "configure"
    try {
        $configureArgs = @(
            "-S", $probe.FullName,
            "-B", $buildDir,
            "-G", $Generator,
            "-DCMAKE_TOOLCHAIN_FILE=$toolchain",
            "-DPS3_SELF_OUTPUT_DIRECTORY=$($probe.FullName)"
        )
        if ($cmakeMakeProgram) {
            $configureArgs += "-DCMAKE_MAKE_PROGRAM=$cmakeMakeProgram"
        }
        Invoke-Checked -FilePath "cmake" -Arguments $configureArgs
        $configure = "PASS"
        $phase = "build"
        Invoke-Checked -FilePath "cmake" -Arguments @("--build", $buildDir)
        $build = "PASS"
    } catch {
        if ($phase -eq "configure") {
            $configure = "FAIL"
        } else {
            $build = "FAIL"
        }
        $results += [pscustomobject]@{
            name = $probe.Name
            configure = $configure
            build = $build
            self = $manifestByName[$probe.Name]
            message = $_.Exception.Message
        }
        continue
    }

    $results += [pscustomobject]@{
        name = $probe.Name
        configure = $configure
        build = $build
        self = $manifestByName[$probe.Name]
        message = ""
    }
}

# Every manifest row gets a line, also when its SELF is missing, so one
# missing program does not hide the results of all the others.
$missing = @()
foreach ($row in $rows) {
    # A blank SELF would name the repository folder, and a folder is no program:
    # only a file at the path counts.
    $built = $false
    if (-not [string]::IsNullOrWhiteSpace($row.relative_self)) {
        $selfPath = Join-Path $RepoRoot $row.relative_self
        $built = Test-Path -LiteralPath $selfPath -PathType Leaf
    }
    if (-not $built) {
        $missing += $row.relative_self
        $results += [pscustomobject]@{
            name = $row.name
            configure = ""
            build = ""
            self = $row.relative_self
            message = "manifest self was not built"
        }
    }
}

$csv = Join-Path $BuildRoot "regression-build.csv"
$results | Export-Csv -NoTypeInformation -Path $csv
Write-Host "regression build results: $csv"
$failed = @($results | Where-Object { $_.configure -eq "FAIL" -or $_.build -eq "FAIL" })
Write-Host ("probes: {0}, configure or build failed: {1}, manifest selves missing: {2}" -f $probeDirs.Count, $failed.Count, $missing.Count)
if ($failed.Count -gt 0 -or $missing.Count -gt 0) {
    foreach ($m in $missing) { Write-Host "missing: $m" }
    exit 1
}
