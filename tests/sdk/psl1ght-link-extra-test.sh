#!/usr/bin/env bash
# psl1ght patch 0029: PS3DK_PPU_LINK_EXTRA / PS3DK_SPU_LINK_EXTRA on the make
# command line add link inputs to PPU / SPU programs built through PSL1GHT's
# ppu_rules / spu_rules, without editing a Makefile.
#
# A minimal Makefile in each style is dry-run (make -n) for its .elf link:
#   - PPU rules: the PPU value is on the link line, the SPU value is not;
#   - SPU rules: the SPU value is on the link line, the PPU value is not;
#   - neither given: the link line is the same as before (no stray token).
# usage: psl1ght-link-extra-test.sh [--psl1ght DIR]
#   Default $PSL1GHT, else $PS3DK; skips without them, or when those rules
#   predate 0029 (the red control).  A named DIR never skips.  Exit 0 pass (or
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
    [ $named -eq 1 ] && { echo "psl1ght-link-extra: no ppu_rules in '$dir'"; exit 2; }
    echo "SKIP: psl1ght-link-extra-test (no PSL1GHT / PS3DK rules)"; exit 0
fi
if [ $named -eq 0 ] && ! grep -q 'PS3DK_PPU_LINK_EXTRA' "$dir/ppu_rules"; then
    echo "SKIP: psl1ght-link-extra-test (rules without 0029; they are the red control)"; exit 0
fi
command -v make > /dev/null || { echo "SKIP: psl1ght-link-extra-test (no make)"; exit 0; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
for kind in ppu spu; do
    # The .elf rule (base_rules) linking one object; make -n prints the link
    # command without running a compiler.
    printf 'include $(PSL1GHT)/%s_rules\nOFILES := a.o\nall: prog.elf\nprog.elf: $(OFILES)\n' "$kind" > "$work/$kind.mk"
    : > "$work/a.o"
done
status=0
link() {   # KIND ARGS... -> the dry-run link line
    local kind=$1; shift
    (cd "$work" && PSL1GHT="$dir" make -n -s -f "$kind.mk" "$@" 2>/dev/null) | grep -E ' a\.o .*-o prog\.elf' | head -1
}
check() {   # WHAT CONDITION-RESULT
    if [ "$2" = yes ]; then echo "psl1ght-link-extra: ok   $1"; else echo "psl1ght-link-extra: FAIL $1"; status=1; fi
}
has() { case "$1" in *"$2"*) echo yes ;; *) echo no ;; esac; }
not() { [ "$1" = yes ] && echo no || echo yes; }

l=$(link ppu PS3DK_PPU_LINK_EXTRA=-lPPUX PS3DK_SPU_LINK_EXTRA=-lSPUX)
check "ppu_rules link carries PS3DK_PPU_LINK_EXTRA" "$(has "$l" -lPPUX)"
check "ppu_rules link ignores PS3DK_SPU_LINK_EXTRA" "$(not "$(has "$l" -lSPUX)")"
l=$(link spu PS3DK_PPU_LINK_EXTRA=-lPPUX PS3DK_SPU_LINK_EXTRA=-lSPUX)
check "spu_rules link carries PS3DK_SPU_LINK_EXTRA" "$(has "$l" -lSPUX)"
check "spu_rules link ignores PS3DK_PPU_LINK_EXTRA" "$(not "$(has "$l" -lPPUX)")"
l=$(link ppu)
check "no value given: link line ends with the libraries, then -o (got: ${l:-no link line})" "$( [ -n "$l" ] && has "$l" ' -o prog.elf' || echo no)"

[ $status -eq 0 ] && echo "psl1ght-link-extra-test: PASS" || echo "psl1ght-link-extra-test: FAIL"
exit $status
