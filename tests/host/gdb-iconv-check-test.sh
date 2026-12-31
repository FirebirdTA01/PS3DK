#!/usr/bin/env bash
# check_gdb_has_iconv, the iconv-presence check the Windows packager runs on the
# shipped powerpc64-ps3-elf-gdb.exe: the .exe must carry a real iconv (the
# libiconv_open / _libiconv_version symbol table entries), not GDB's stand-in
# for it.  Without iconv, GDB cannot convert a symbol name from the host
# encoding (CP1252 on Windows) to UTF-32, so every name lookup fails.
#
# The function is extracted from scripts/package-windows-release.sh.  The check
# runs the host nm on the .exe and looks for the libiconv symbols; this test
# builds two tiny objects with the host cc — one that defines the libiconv
# symbols and one that does not — links each to an executable, and asserts the
# check passes on the first and fails on the second.  A wrong field offset in
# the symbol-name extraction (the control) makes the first case fail.
#
# usage: gdb-iconv-check-test.sh   Exit 0 pass, 1 fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
pkg="$root/scripts/package-windows-release.sh"
status=0
ok()   { echo "gdb-iconv-check: ok   $*"; }
fail() { echo "gdb-iconv-check: FAIL $*"; status=1; }

# Extract the check_gdb_has_iconv function from the packager.
func=$(awk '/^check_gdb_has_iconv\(\) \{$/{f=1} f{print} f && /^\}$/{exit}' "$pkg")
if [[ -z "$func" ]]; then
    fail "check_gdb_has_iconv() not found in package-windows-release.sh"
    echo "gdb-iconv-check: FAIL (1)"
    exit 1
fi

# A host C compiler and an nm that can read the objects we build.  On the CI
# image and in the release job the host cc is cc/gcc and nm is the host nm; on a
# Windows-hosted cross build the packager uses ${HOST_TRIPLE}-nm, but this test
# builds native objects, so the host nm is the right one.
cc="${CC:-cc}"
command -v "$cc" >/dev/null 2>&1 || cc="${CC:-gcc}"
nm_tool="${NM:-nm}"
command -v "$nm_tool" >/dev/null 2>&1 || nm_tool="${HOST_TRIPLE:-}-nm"
command -v "$nm_tool" >/dev/null 2>&1 || {
    echo "gdb-iconv-check: SKIP (no host nm on PATH)"
    exit 0
}

work="${TMPDIR:-/tmp}/ps3dk-gdb-iconv-check.$$"
mkdir -p "$work"; trap 'rm -rf "$work"' EXIT

# Call the function on a file; print the exit status.
run_check() {
    ( eval "$func"; check_gdb_has_iconv "$1" >/dev/null 2>&1; echo $? )
}

# An object that defines the libiconv symbols GDB's real iconv provides, and one
# that does not.  Linked to an executable so nm sees a symbol table.
cat >"$work/with_iconv.c" <<'EOF'
const char *_libiconv_version = "2";
void *libiconv_open(const char *t, const char *f) { (void)t; (void)f; return 0; }
int main(void) { return 0; }
EOF
cat >"$work/without_iconv.c" <<'EOF'
int main(void) { return 0; }
EOF

if ! "$cc" -o "$work/with_iconv.exe" "$work/with_iconv.c" 2>"$work/cc.err"; then
    # A cross compiler cannot link a native executable; skip rather than fail.
    echo "gdb-iconv-check: SKIP (host cc cannot build a test executable: $(head -1 "$work/cc.err"))"
    exit 0
fi
"$cc" -o "$work/without_iconv.exe" "$work/without_iconv.c" 2>/dev/null || {
    echo "gdb-iconv-check: SKIP (host cc cannot build a test executable)"
    exit 0
}

# 1. An executable WITH the libiconv symbols: passes.
if [[ "$(run_check "$work/with_iconv.exe")" == "0" ]]; then
    ok "an executable with libiconv_open / _libiconv_version passes"
else
    fail "an executable with libiconv_open / _libiconv_version was refused"
fi

# 2. An executable WITHOUT them (GDB's stand-in): fails.
if [[ "$(run_check "$work/without_iconv.exe")" != "0" ]]; then
    ok "an executable without the libiconv symbols fails"
else
    fail "an executable without the libiconv symbols passed"
fi

# 3. A missing file: fails (the check must not pass on an objdump/nm error).
if [[ "$(run_check "$work/does-not-exist.exe")" != "0" ]]; then
    ok "a missing executable fails"
else
    fail "a missing executable passed"
fi

echo "gdb-iconv-check: $([[ $status -eq 0 ]] && echo PASS || echo "FAIL")"
exit $status
