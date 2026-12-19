#!/usr/bin/env bash
# check_gdb_imports, the import-table check the Windows packager runs on the
# shipped powerpc64-ps3-elf-gdb.exe: every imported DLL name must be a Windows
# system DLL.  mingw-w64 import libraries write the classic names in upper case
# (KERNEL32.dll), so the check lower-cases each name before comparing; the UCRT
# names (api-ms-win-crt-*.dll, ucrtbase.dll) are system DLLs too.  An empty
# list, or one without kernel32.dll, fails: an objdump that errored prints
# nothing and must not pass as "all good".
#
# The function is extracted from scripts/package-windows-release.sh and called
# with four lists: a real one with KERNEL32.dll in capitals (passes), the same
# plus libgmp-10.dll (fails), the same plus libwinpthread-1.dll (fails), and an
# empty list (fails).  A wrong field offset in the extraction makes the first
# case fail, which is the control.
#
# usage: gdb-exe-import-check-test.sh   Exit 0 pass, 1 fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
pkg="$root/scripts/package-windows-release.sh"
status=0
ok()   { echo "gdb-exe-import-check: ok   $*"; }
fail() { echo "gdb-exe-import-check: FAIL $*"; status=1; }

# Extract the check_gdb_imports function from the packager.
func=$(awk '/^check_gdb_imports\(\) \{$/{f=1} f{print} f && /^\}$/{exit}' "$pkg")
if [[ -z "$func" ]]; then
    fail "check_gdb_imports() not found in package-windows-release.sh"
    echo "gdb-exe-import-check: FAIL (1)"
    exit 1
fi

# Call the function with a list of names; print the exit status.
run_check() {
    ( eval "$func"; check_gdb_imports "$@" >/dev/null 2>&1; echo $? )
}

# 1. A real list with KERNEL32.dll in capitals: passes.
real=(KERNEL32.dll MFC42.dll msvcrt.dll USER32.dll ADVAPI32.dll WS2_32.dll)
# MFC42.dll is not in the allowed list; use only real system names here.
real=(KERNEL32.dll msvcrt.dll USER32.dll ADVAPI32.dll WS2_32.dll)
if [[ "$(run_check "${real[@]}")" == "0" ]]; then
    ok "a real list with KERNEL32.dll in capitals passes"
else
    fail "a real list with KERNEL32.dll in capitals was refused"
fi

# 2. The same plus libgmp-10.dll: fails.
if [[ "$(run_check "${real[@]}" libgmp-10.dll)" != "0" ]]; then
    ok "the real list plus libgmp-10.dll fails"
else
    fail "the real list plus libgmp-10.dll passed"
fi

# 3. The same plus libwinpthread-1.dll: fails.
if [[ "$(run_check "${real[@]}" libwinpthread-1.dll)" != "0" ]]; then
    ok "the real list plus libwinpthread-1.dll fails"
else
    fail "the real list plus libwinpthread-1.dll passed"
fi

# 4. An empty list: fails.
if [[ "$(run_check)" != "0" ]]; then
    ok "an empty list fails"
else
    fail "an empty list passed"
fi

# 5. A list without kernel32.dll: fails (the check requires it).
if [[ "$(run_check msvcrt.dll user32.dll)" != "0" ]]; then
    ok "a list without kernel32.dll fails"
else
    fail "a list without kernel32.dll passed"
fi

# 6. The UCRT names are system DLLs: passes.
ucrt=(KERNEL32.dll msvcrt.dll api-ms-win-crt-runtime-l1-1-0.dll ucrtbase.dll)
if [[ "$(run_check "${ucrt[@]}")" == "0" ]]; then
    ok "the UCRT names (api-ms-win-crt-*.dll, ucrtbase.dll) pass"
else
    fail "the UCRT names were refused"
fi

echo "gdb-exe-import-check: $([[ $status -eq 0 ]] && echo PASS || echo "FAIL")"
exit $status
