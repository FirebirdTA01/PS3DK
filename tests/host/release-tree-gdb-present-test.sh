#!/usr/bin/env bash
# The Windows release tree must ship ppu/bin/powerpc64-ps3-elf-gdb.exe: the
# shipped PPU GDB is the top gap for engine ports (EMP), and build_gdb() in
# build-ppu-toolchain.sh cross-builds it against the pinned static GMP/MPFR/
# libiconv for the Windows host triple.  The requirement lives in
# cmake/ps3-required-artifacts.txt as a ppu_bin row (package-only: it ships in
# the final Windows package, not the separate host-tools archive).
#
# This test runs the real check-release-tree.sh on small synthetic trees whose
# manifest carries a ppu_bin row, and reads only the "required artifacts (from
# the manifest)" section's verdict (the other sections fail on a synthetic tree,
# as they should):
#   a tree whose ppu/bin/powerpc64-ps3-elf-gdb.exe is present   -> ok
#   the same tree with the .exe missing                          -> FAIL naming it
#   a manifest with no ppu_bin row                                 -> the row is simply not required
#
# usage: release-tree-gdb-present-test.sh   Exit 0 pass, 1 fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
crt="$root/scripts/check-release-tree.sh"
status=0
ok()   { echo "release-tree-gdb-present: ok   $*"; }
fail() { echo "release-tree-gdb-present: FAIL $*"; status=1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

# The real manifest, truncated to its header + a ppu_bin row + one ppu_stub row
# so the section under test is the only thing that can pass or fail.
manifest_with_ppu_bin() {
    {
        grep -E '^#( |$)' "$root/cmake/ps3-required-artifacts.txt" | head -40
        echo "ppu_bin   ppu/bin/powerpc64-ps3-elf-gdb.exe"
        echo "ppu_stub  ppu/lib/libfoo.a"
    } > "$1"
}

# section <tree> <manifest>: the whole checker output (the manifest section is
# the only one that can pass or fail on a synthetic tree; the rest failing is
# expected and ignored).
section() {
    bash "$crt" "$1" --manifest "$2" 2>&1
}

# Build a synthetic tree: install/ppu/bin/<exe> and install/ppu/lib/libfoo.a.
# The second argument is "yes" to create the GDB .exe, "no" to leave it out.
mk_tree() {
    local tree="$1" want_exe="$2"
    mkdir -p "$tree/install/ppu/bin" "$tree/install/ppu/lib"
    [ "$want_exe" = yes ] && : > "$tree/install/ppu/bin/powerpc64-ps3-elf-gdb.exe"
    : > "$tree/install/ppu/lib/libfoo.a"
}

# 1. present -> ok
t1="$work/present"; mk_tree "$t1" yes
manifest_with_ppu_bin "$work/m1"
out=$(section "$t1/install" "$work/m1")
if grep -qE '^  ok      [0-9]+/[0-9]+ manifest-required artifacts present' <<< "$out" \
   && ! grep -q 'missing ppu_bin' <<< "$out"; then
    ok "a tree with the GDB .exe present passes the manifest section"
else
    fail "present tree not accepted"; sed 's/^/    /' <<< "$out"
fi

# 2. missing -> FAIL naming the .exe
t2="$work/missing"; mk_tree "$t2" no
out=$(section "$t2/install" "$work/m1")
if grep -q 'missing ppu_bin: ppu/bin/powerpc64-ps3-elf-gdb.exe' <<< "$out"; then
    ok "a tree missing the GDB .exe is refused, naming it"
else
    fail "missing tree not refused as expected"; sed 's/^/    /' <<< "$out"
fi

# 3. a manifest with no ppu_bin row does not require the .exe
t3="$work/norow"; mk_tree "$t3" no
{
    grep -E '^#( |$)' "$root/cmake/ps3-required-artifacts.txt" | head -40
    echo "ppu_stub  ppu/lib/libfoo.a"
} > "$work/m3"
out=$(section "$t3/install" "$work/m3")
if ! grep -q 'powerpc64-ps3-elf-gdb' <<< "$out"; then
    ok "a manifest with no ppu_bin row does not require the GDB .exe"
else
    fail "a rowless manifest still demanded the .exe"; sed 's/^/    /' <<< "$out"
fi

# 4. the real manifest carries the ppu_bin row (the requirement is not lost)
if grep -qE '^ppu_bin[[:space:]]+ppu/bin/powerpc64-ps3-elf-gdb\.exe' \
   "$root/cmake/ps3-required-artifacts.txt"; then
    ok "the repository manifest requires ppu/bin/powerpc64-ps3-elf-gdb.exe"
else
    fail "the repository manifest has no ppu_bin row for the GDB .exe"
fi

[ "$status" -eq 0 ] && echo "release-tree-gdb-present: PASS" || echo "release-tree-gdb-present: FAIL"
exit "$status"