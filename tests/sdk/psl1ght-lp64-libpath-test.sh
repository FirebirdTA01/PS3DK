#!/usr/bin/env bash
# psl1ght patch 0030: in the PSL1GHT build mode (LP64), ppu_rules puts the
# LP64 library directories (ppu/lib/lp64, portlibs/ppu/lib/lp64) on the link
# line ahead of a Makefile's own -L$(PSL1GHT)/ppu/lib, so LP64 programs link
# against the LP64 archives instead of the ILP32 ones.
#
# A minimal PSL1GHT-style Makefile (LIBPATHS from LIBPSL1GHT_LIB, LDFLAGS from
# MACHDEP) is dry-run (make -n) for its .elf link:
#   - PS3DK_PPU_MULTIDIR=lp64: both LP64 directories, before -L.../ppu/lib;
#   - PS3DK_PPU_MULTIDIR=. (ILP32): no LP64 directory;
#   - on a POSIX host, the detection itself: a stand-in ppu-gcc answering
#     -print-multi-directory with lp64, then with "." (Windows make cannot run
#     a script as ppu-gcc, so these rows run on Linux only).
# usage: psl1ght-lp64-libpath-test.sh [--psl1ght DIR]
#   Default $PSL1GHT, else $PS3DK; skips without them, or when those rules
#   predate 0030 (the red control).  A named DIR never skips.  Exit 0 pass (or
#   skip), 1 fail, 2 usage.
set -u
dir=""; named=0
while [ $# -gt 0 ]; do
    case $1 in
        --psl1ght) dir=$2; named=1; shift 2 ;;
        *) echo "usage: $0 [--psl1ght DIR]"; exit 2 ;;
    esac
done
[ -n "$dir" ] || dir=${PSL1GHT:-${PS3DK:-}}
if [ -z "$dir" ] || [ ! -f "$dir/ppu_rules" ]; then
    [ $named -eq 1 ] && { echo "psl1ght-lp64-libpath: no ppu_rules in '$dir'"; exit 2; }
    echo "SKIP: psl1ght-lp64-libpath-test (no PSL1GHT / PS3DK rules)"; exit 0
fi
if [ $named -eq 0 ] && ! grep -q 'PS3DK_PPU_MULTIDIR' "$dir/ppu_rules"; then
    echo "SKIP: psl1ght-lp64-libpath-test (rules without 0030; they are the red control)"; exit 0
fi
command -v make > /dev/null || { echo "SKIP: psl1ght-lp64-libpath-test (no make)"; exit 0; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
cat > "$work/app.mk" <<'EOF'
include $(PSL1GHT)/ppu_rules
LDFLAGS := $(MACHDEP)
LIBPATHS := $(LIBPSL1GHT_LIB)
OFILES := a.o
all: prog.elf
prog.elf: $(OFILES)
EOF
: > "$work/a.o"
status=0
link() {   # MAKE-ARGS... -> the dry-run link line
    (cd "$work" && PSL1GHT="$dir" make -n -s -f app.mk "$@" 2>/dev/null) | grep -E ' a\.o .*-o prog\.elf' | head -1
}
check() { if [ "$2" = yes ]; then echo "psl1ght-lp64-libpath: ok   $1"; else echo "psl1ght-lp64-libpath: FAIL $1"; status=1; fi; }
lp64_first() {   # LINE -> yes when ppu/lib/lp64 and portlibs/ppu/lib/lp64 both come before -L.../ppu/lib
    awk -v line="$1" 'BEGIN {
        n = split(line, w, " "); a = b = c = 0
        for (i = 1; i <= n; i++) {
            if (w[i] ~ /\/ppu\/lib\/lp64$/ && w[i] !~ /portlibs/ && !a) a = i
            if (w[i] ~ /portlibs\/ppu\/lib\/lp64$/ && !b) b = i
            if (w[i] ~ /\/ppu\/lib$/ && w[i] !~ /portlibs/ && !c) c = i
        }
        print (a && b && c && a < c && b < c) ? "yes" : "no" }'
}
no_lp64() { case "$1" in *lp64*) echo no ;; *) echo yes ;; esac; }

l=$(link PS3DK_PPU_MULTIDIR=lp64)
check "PS3DK_PPU_MULTIDIR=lp64: LP64 directories before -L.../ppu/lib (got: ${l:-no link line})" "$(lp64_first "$l")"
l=$(link PS3DK_PPU_MULTIDIR=.)
check "PS3DK_PPU_MULTIDIR=. (ILP32): no LP64 directory" "$( [ -n "$l" ] && no_lp64 "$l" || echo no)"
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) echo "psl1ght-lp64-libpath: detection rows skipped (Windows make cannot run a script as ppu-gcc)" ;;
    *)
        fake=$work/ps3dev; mkdir -p "$fake/ppu/bin"
        for answer in lp64 .; do
            printf '#!/bin/sh\n[ "$1" = -print-multi-directory ] && echo %s\n' "$answer" > "$fake/ppu/bin/ppu-gcc"
            chmod +x "$fake/ppu/bin/ppu-gcc"
            l=$(PS3DEV="$fake" link)
            if [ "$answer" = lp64 ]; then
                check "detected LP64 compiler: LP64 directories first" "$(lp64_first "$l")"
            else
                check "detected ILP32 compiler: no LP64 directory" "$( [ -n "$l" ] && no_lp64 "$l" || echo no)"
            fi
        done ;;
esac
[ $status -eq 0 ] && echo "psl1ght-lp64-libpath-test: PASS" || echo "psl1ght-lp64-libpath-test: FAIL"
exit $status
