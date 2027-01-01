# hook-check.ps1 <build dir> <SELF target> <main object, relative to the target's object dir> [<module target>]
# Does a built SELF carry the ps3dk-run hook?  For a Ninja build on Windows; hook-check.py is the same check for any
# generator and host (and the copy CI exercises).  A SELF is compressed and its ELF usually stripped, so the build is
# checked: (1) the target's link line holds ps3dk_run_hook.c.obj and its hook_main wrapper; (2) nm: ps3dk_run_hook_start
# defined, the wrapper defines __wrap_main and calls __real_main, and the target's main object defines main (or older:
# wrapper defines main and calls ps3dk_sample_main, target defines ps3dk_sample_main); (3) the ELF holds
# "ps3dk-run-watchdog" and "ps3dk-run="; (4) a named module has neither string and no hook object on its link line;
# (5) the build was configured with PS3_LOADER_HOOK or run-hook-inject.cmake and the SELF is not older than its ELF.  The target is found
# by its link edge in build.ninja wherever it is defined (the top project or an add_subdirectory); its objects
# (<subdir>/CMakeFiles/<target>.dir/...) and its ELF come from that edge.  Prints the SELF sha256; exit 0 only when
# every check holds.  nm: $env:PS3DEV/ppu/bin/powerpc64-ps3-elf-nm.exe, or $env:PS3DK_NM.
$ErrorActionPreference = 'Stop'
if ($args.Count -lt 3) { 'usage: hook-check.ps1 <build dir> <SELF target> <main object rel path> [<module target>]'; exit 2 }
$b, $t, $mainRel = $args[0], $args[1], $args[2]; $mod = if ($args.Count -ge 4) { $args[3] } else { $null }
$nm = if ($env:PS3DK_NM) { $env:PS3DK_NM } elseif ($env:PS3DEV) { "$env:PS3DEV/ppu/bin/powerpc64-ps3-elf-nm.exe" } else { 'powerpc64-ps3-elf-nm' }
$ninja = ((Get-Content -Raw "$b/build.ninja") -replace "`r`n", "`n") -replace '\$\n', ' '
# A path from build.ninja: absolute ones (an output directory outside the build) stay as they are.
function In-Build([string]$p) { if ([System.IO.Path]::IsPathRooted($p)) { $p } else { "$b/$p" } }

# The link edge: "build <output>: <LANG>_EXECUTABLE_LINKER__<target>_<config> <inputs> [| ...]".
function Find-LinkEdge([string]$x) {
    $rx = '(?m)^build (.+?): (\w+_(?:EXECUTABLE|MODULE_LIBRARY|SHARED_LIBRARY)_LINKER__' + [regex]::Escape($x.Replace('.', '.2e').Replace('+', '.2b')) + '(?:_\w*)?)( [^\r\n]*)?$'
    # The rule name alone is ambiguous (Game_aux_Release could be Game with configuration "aux_Release"),
    # so an edge counts only when its objects come from this target's own CMakeFiles/<target>.dir/.
    $own = '(^|/)CMakeFiles/' + [regex]::Escape($x) + '\.dir/'
    foreach ($m in [regex]::Matches($ninja, $rx)) {
        $toks = @([regex]::Matches($m.Groups[3].Value, '(?:\$.|[^\s$])+') | ForEach-Object { $_.Value -replace '\$ ', ' ' -replace '\$:', ':' })
        $ins = @(); foreach ($k in $toks) { if ($k -eq '|' -or $k -eq '||') { break }; $ins += $k }
        if (-not ($ins | Where-Object { ($_ -replace '\\', '/') -match $own })) { continue }
        # the first output is the linked file; a target with post-build steps lists more outputs after it
        $outs = @([regex]::Matches($m.Groups[1].Value, '(?:\$.|[^\s$])+') | ForEach-Object { $_.Value -replace '\$ ', ' ' -replace '\$:', ':' })
        return [pscustomobject]@{ Line = $m.Value; Output = $outs[0]; Inputs = $ins }
    }
    $null
}
function First-File([string[]]$paths) { foreach ($p in $paths) { if ($p -and (Test-Path -LiteralPath $p -PathType Leaf)) { return (Get-Item -LiteralPath $p) } }; $null }
function Syms([string]$f) { if ($f -and (Test-Path -LiteralPath $f)) { & $nm $f | ForEach-Object { $_.Trim() } } else { @() } }

$edge = Find-LinkEdge $t
$ll = if ($edge) { $edge.Line } else { '' }
$ins = if ($edge) { $edge.Inputs } else { @() }
$objDirRel = ($ins | Where-Object { ($_ -replace '\\', '/') -match "(^|/)CMakeFiles/$([regex]::Escape($t))\.dir/" } | Select-Object -First 1)
$o = if ($objDirRel) { In-Build (($objDirRel -replace '\\', '/') -replace "(^|.*/)(CMakeFiles/$([regex]::Escape($t))\.dir)/.*$", '$1$2') } else { "$b/CMakeFiles/$t.dir" }
$wrap = $ins | Where-Object { (Split-Path $_ -Leaf) -match "^hook_main_$([regex]::Escape($t))\.(c|cpp)\.(o|obj)$" } | Select-Object -First 1
$hook = $ins | Where-Object { (Split-Path $_ -Leaf) -match '^ps3dk_run_hook\.c\.(o|obj)$' } | Select-Object -First 1
$c1 = [bool]$hook -and [bool]$wrap
$hs = Syms $(if ($hook) { In-Build $hook }); $ws = Syms $(if ($wrap) { In-Build $wrap }); $ms = Syms "$o/$mainRel"
$newForm = ($ws -match ' [TD] __wrap_main$').Count -gt 0 -and ($ws -match '(^| )U __real_main$').Count -gt 0 -and ($ms -match ' [TD] main$').Count -gt 0
$oldForm = ($ws -match ' [TD] main$').Count -gt 0 -and ($ws -match '(^| )[Uw] ps3dk_sample_main$').Count -gt 0 -and ($ms -match ' [TD] (ps3dk_sample_main|_Z17ps3dk_sample_main[A-Za-z0-9_]*)$').Count -gt 0
$c2 = ($hs -match ' [TD] ps3dk_run_hook_start$').Count -gt 0 -and ($newForm -or $oldForm)
function Output-Candidates($e, [string]$name) {
    $c = New-Object System.Collections.Generic.List[string]
    if ($e) { $c.Add((In-Build $e.Output)); $c.Add((In-Build "$($e.Output).elf")) }
    $c.Add("$b/$name.elf"); $c.Add("$b/$name")
    , $c.ToArray()
}
$elfItem = First-File (Output-Candidates $edge $t)
$elf = if ($elfItem) { [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($elfItem.FullName)) } else { '' }
$c3 = $elf.Contains('ps3dk-run-watchdog') -and $elf.Contains('ps3dk-run=')
# On either PPU ABI the symbol gives the descriptor address and the code size.
# The descriptor's first word points to the code. Check all direct calls and tail branches.
function Test-ProcessExitWrapper([string]$file) {
    $objdump = $nm -replace 'nm(\.exe)?$', 'objdump$1'
    $sym = & $nm -S $file | Where-Object { $_ -cmatch ' D __wrap_sysProcessExit$' }
    if ($LASTEXITCODE -ne 0 -or !$sym -or $sym -cnotmatch '^(\w+) (\w+) D ') { return $false }
    $opd = [Convert]::ToInt64($Matches[1], 16)
    $size = [Convert]::ToInt64($Matches[2], 16)
    $desc = & $objdump -s -j .opd "--start-address=$opd" "--stop-address=$($opd + 4)" $file
    if ($LASTEXITCODE -ne 0 -or ($desc -join "`n") -notmatch '(?m)^\s*[0-9a-f]+ ([0-9a-f]{8})\s') { return $false }
    $start = [Convert]::ToInt64($Matches[1], 16)
    $calls = & $objdump -d $file | Select-String '^\s*([0-9a-f]+):.*\bbl?a?\s+[\da-f]+ <__sys_process_exit>$'
    if ($LASTEXITCODE -ne 0 -or !$calls) { return $false }
    foreach ($call in $calls) {
        $address = [Convert]::ToInt64($call.Matches[0].Groups[1].Value, 16)
        if ($address -lt $start -or $address -ge $start + $size) { return $false }
    }
    return $true
}
$c6 = $elf.Length -ge 20 -and ([int]$elf[19] -ne 21 -or (Test-ProcessExitWrapper $elfItem.FullName))
$c4 = $true
if ($mod) {
    $medge = Find-LinkEdge $mod
    $modItem = First-File (Output-Candidates $medge $mod)
    $m = if ($modItem) { [System.Text.Encoding]::ASCII.GetString([System.IO.File]::ReadAllBytes($modItem.FullName)) } else { '' }
    $ml = if ($medge) { $medge.Line } else { '' }
    $c4 = [bool]$modItem -and -not $m.Contains('ps3dk-run-watchdog') -and -not $m.Contains('ps3dk-run=') -and $ml -and -not $ml.Contains('ps3dk_run_hook')
}
$cfg = @(Select-String -Path "$b/CMakeCache.txt" -Pattern '^(?:CMAKE_PROJECT_INCLUDE:[^=]*=.*run-hook-inject\.cmake|PS3_LOADER_HOOK:[^=]*=(?:ON|TRUE|YES|1)$)' | ForEach-Object Line)
$selfCands = New-Object System.Collections.Generic.List[string]
if ($elfItem) { $selfCands.Add([System.IO.Path]::ChangeExtension($elfItem.FullName, '.self')); $selfCands.Add("$($elfItem.FullName).self") }
$selfCands.Add("$b/$t.self")
$self = First-File $selfCands.ToArray()
$c5 = $cfg.Count -ge 1 -and [bool]$self -and [bool]$elfItem -and $self.LastWriteTime -ge $elfItem.LastWriteTime
"$t link line has the hook and wrapper objects: $c1"
"objects: ps3dk_run_hook_start defined, wrapper defines __wrap_main and calls __real_main, target defines main (or older form): $c2"
"ELF strings ps3dk-run-watchdog and ps3dk-run=: $c3"
if ($mod) { "module $mod has no hook: $c4" }
"configured with PS3_LOADER_HOOK or run-hook-inject.cmake, SELF not older than its ELF: $c5"
if ($self) { "self $($self.Name) sha256 $((Get-FileHash -Algorithm SHA256 $self.FullName).Hash.ToLower())" }
"PPU direct branches to the exit import stay inside the wrapper: $c6"
if ($c1 -and $c2 -and $c3 -and $c4 -and $c5 -and $c6) { 'HOOK PRESENT' + $(if ($mod) { ' (module: ABSENT)' } else { '' }); exit 0 }
'HOOK CHECK FAILED'; exit 1
