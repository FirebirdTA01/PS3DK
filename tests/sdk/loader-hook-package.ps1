# Each job gets its own unpacked SDK. Only the smoke test takes its hook
# and toolchain files from the checkout.
param(
    [Parameter(Mandatory)][string]$Zip,
    [Parameter(Mandatory)][string]$Sha256,
    [Parameter(Mandatory)][ValidateSet('smoke','package','source')][string]$Suite,
    [int]$Shard = 0,
    [int]$Shards = 1
)
$ErrorActionPreference = 'Stop'
function Show-Version([string]$Tool) {
    if (-not (Get-Command $Tool -CommandType Application -ErrorAction SilentlyContinue)) {
        throw "Missing required executable: $Tool"
    }
    Write-Host "$Tool version"
    & $Tool --version
    if ($LASTEXITCODE) { throw "Could not get version of $Tool" }
}
Show-Version cmake
Show-Version python
Show-Version pwsh

# Use the same win_amd64 wheel for smoke and release, even on images with Ninja.
$pin = Join-Path $env:RUNNER_TEMP 'loader-ninja.txt'
$ninja = Join-Path $env:RUNNER_TEMP 'loader-ninja'
'ninja==1.11.1.4 --hash=sha256:4617b3c12ff64b611a7d93fd9e378275512bb36eff8babff7c83f5116b4f8d66' |
    Set-Content -LiteralPath $pin -Encoding ascii
python -m pip install --disable-pip-version-check --require-hashes --only-binary :all: --no-deps --target $ninja -r $pin
if ($LASTEXITCODE) { throw 'Pinned Ninja installation failed' }
$env:PATH = "$ninja\bin;$env:PATH"
Show-Version "$ninja\bin\ninja.exe"

if ((Get-FileHash -Algorithm SHA256 -LiteralPath $Zip).Hash -ne $Sha256) {
    throw "SDK digest mismatch for $Zip"
}
$root = Join-Path $env:RUNNER_TEMP 'loader-sdk'
New-Item -ItemType Directory -Path $root | Out-Null
& "$env:SystemRoot\System32\tar.exe" -xf $Zip -C $root --strip-components 1
if ($LASTEXITCODE) { throw 'SDK extraction failed' }
$env:PS3DK = $root
$env:PS3DEV = $env:PSL1GHT = $root.Replace('\','/')
$env:PATH = "$root\bin;$root\ppu\bin;$root\spu\bin;$root\make\bin;$env:PATH"
$env:CMAKE_BUILD_PARALLEL_LEVEL = '4'
python "$PSScriptRoot/loader-hook-samples.py" "$env:RUNNER_TEMP/loader-build" --suite $Suite --shard $Shard --shards $Shards
if ($LASTEXITCODE) { throw "Loader sample check failed in $Suite" }
if ($Suite -eq 'source') {
    # The bundled make uses the same shell and utilities as setup.cmd.
    $env:PATH += ";$env:ProgramFiles\Git\usr\bin"
    python "$PSScriptRoot/loader-hook-make-test.py"
    if ($LASTEXITCODE) { throw 'Loader Makefile check failed' }
}
