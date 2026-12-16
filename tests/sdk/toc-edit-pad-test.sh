#!/usr/bin/env bash
# An ILP32 .toc is left out of ld's TOC edit (binutils patch 0008).
#
# ppc64_elf_edit_toc works on 8-byte entries: it drops TOC entries referenced
# only from removed sections and shuffles the rest down 8 bytes at a time.
# A CellOS Lv-2 ILP32 .toc mixes 4-byte address words (R_PPC64_ADDR32) with
# 8-byte entries that are only 4-byte aligned, so an 8-byte step can span two
# entries and dropping one can move a reference onto the wrong entry.  Patch
# 0008 therefore leaves any .toc that is not a whole number of aligned 8-byte
# ADDR64 entries exactly as the compiler wrote it: no entry is dropped and
# nothing is shuffled.  (tests/sdk/toc-edit-ilp32-test.sh checks the address
# equivalence of that leave-alone on a realistic fixture; this test checks the
# shape of the .got for a plain ILP32 .toc.)
#
# Generates a .toc of N 4-byte entries (N odd): entries 0 and 1 are referenced
# only from a section --gc-sections removes, the rest from the entry function.
# Because the .toc is left unedited, every entry survives: the output .got must
# hold exactly N words, entry i = the address of d<i>, with no dropped entry
# and no pad word.  Each N is linked with glibc's MALLOC_PERTURB_ unset, 85 and
# 170; an unedited .toc carries no over-read bytes, so the result must not depend
# on the heap.  The checker's own controls: a .got image with a dropped entry, a
# pad word, a wrong entry or the pre-0008 edited shape is refused, and so is an
# objcopy, nm, tr or awk that prints its output but exits non-zero.
#
# Linux hosts only (MALLOC_PERTURB_ is glibc's); skips without PS3DEV.
# usage: toc-edit-pad-test.sh [--ps3dev DIR]
set -u
ps3dev="${PS3DEV:-}"
[ "${1:-}" = "--ps3dev" ] && ps3dev="$2"
if [ -z "$ps3dev" ]; then
    echo "toc-edit-pad: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
if [ "$(uname -s)" != Linux ]; then
    echo "toc-edit-pad: SKIP (needs a glibc host for MALLOC_PERTURB_)"
    exit 0
fi
p="$ps3dev/ppu/bin/powerpc64-ps3-elf"
for t in as ld objcopy nm; do
    [ -x "$p-$t" ] || { echo "toc-edit-pad: FAIL: no $p-$t"; exit 1; }
done
for t in od tr awk; do
    command -v $t > /dev/null || { echo "toc-edit-pad: FAIL: no $t on PATH"; exit 1; }
done
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
status=0

# gen <n>: the test source.
gen() {
    local n=$1 i
    printf '\t.section .toc,"aw"\n\t.align 3\n'
    for ((i = 0; i < n; i++)); do printf '.LC%d:\t.long d%d\n' $i $i; done
    printf '\t.section .text.dead,"ax",@progbits\ndead:\n\tlwz 3,.LC0@toc(2)\n\tlwz 4,.LC1@toc(2)\n\tblr\n'
    printf '\t.section .text.live,"ax",@progbits\n\t.globl live\nlive:\n'
    for ((i = 2; i < n; i++)); do printf '\tlwz 3,.LC%d@toc(2)\n' $i; done
    printf '\tblr\n\t.section .data,"aw"\n'
    for ((i = 0; i < n; i++)); do printf 'd%d:\t.long 0x%08x\n' $i $((0x10000000 + i)); done
}

# got_ok <got hex words> <n> <d-symbol table "name addr" lines>: the .got must be
# exactly entries d0..d<n-1>, in order, with no dropped entry and no pad word
# (patch 0008 leaves an ILP32 .toc out of the edit, so every entry survives).
got_ok() {
    local words=$1 n=$2 syms=$3 want="" i a
    for ((i = 0; i < n; i++)); do
        a=$(awk -v s="d$i" '$3 == s { print $1 }' <<< "$syms") || return 1
        [ -n "$a" ] || return 1
        want+=$(printf '%08x' $((16#$a & 0xffffffff)))
    done
    [ "$words" = "$want" ]
}

# The checker's own controls, on n=5 with d0..d4 at 0x08..0x18: the unedited image (d0..d4, no pad) is
# accepted; each fault alone is refused — a dropped leading entry, a wrong last entry, a pad word (either
# perturb pattern) and the pre-0008 edited shape (d2..d4 plus a zero pad, which also drops d0 and d1).
ctl_syms=$'0000000000000008 d d0\n000000000000000c d d1\n0000000000000010 d d2\n0000000000000014 d d3\n0000000000000018 d d4'
if got_ok 000000080000000c000000100000001400000018 5 "$ctl_syms" &&
   ! got_ok 0000000c000000100000001400000018 5 "$ctl_syms" &&
   ! got_ok 000000080000000c000000100000001400000019 5 "$ctl_syms" &&
   ! got_ok 000000080000000c00000010000000140000001855555555 5 "$ctl_syms" &&
   ! got_ok 000000080000000c000000100000001400000018aaaaaaaa 5 "$ctl_syms" &&
   ! got_ok 00000010000000140000001800000000 5 "$ctl_syms"; then
    echo "toc-edit-pad: ok   .got checker separates its controls"
else
    echo "toc-edit-pad: FAIL the .got checker does not separate its controls"; status=1
fi

# extract <objcopy> <nm> <elf>: WORDS = the output .got as hex, SYMS = nm's symbol table.  Every step is
# status-checked (objcopy to a file, then od, then nm); an empty .got or symbol table is a failure too.
extract() {
    local oc=$1 nmt=$2 elf=$3
    WORDS=""; SYMS=""
    rm -f "$work/got.bin"
    "$oc" -O binary --only-section=.got "$elf" "$work/got.bin" || return 1
    [ -s "$work/got.bin" ] || return 1
    WORDS=$(od -An -v -tx1 "$work/got.bin") || return 1
    WORDS=$(tr -d ' \n' <<< "$WORDS") || return 1
    SYMS=$("$nmt" "$elf") || return 1
    [ -n "$WORDS" ] && [ -n "$SYMS" ]
}

# The extraction's own controls, on a real n=5 link: the real tools give the exact image; an objcopy or an nm
# that prints its honest output and then exits 1 is refused.
mkdir -p "$work/bad"
for t in objcopy nm; do
    printf '#!/bin/sh\n"%s" "$@"\nexit 1\n' "$p-$t" > "$work/bad/$t"; chmod +x "$work/bad/$t"
done
gen 5 > "$work/c.s"
if "$p-as" -a64 -mcell "$work/c.s" -o "$work/c.o" && "$p-ld" -e live --gc-sections "$work/c.o" -o "$work/c.elf" &&
   extract "$p-objcopy" "$p-nm" "$work/c.elf" && got_ok "$WORDS" 5 "$SYMS" &&
   ! extract "$work/bad/objcopy" "$p-nm" "$work/c.elf" &&
   ! extract "$p-objcopy" "$work/bad/nm" "$work/c.elf"; then
    echo "toc-edit-pad: ok   extraction is exact with the real tools and refuses a tool that exits 1"
else
    echo "toc-edit-pad: FAIL extraction controls"; status=1
fi

# tr and awk in the conversion path: wrapped to run the real tool and then exit 1 (first on PATH), each must make
# extraction or the checker fail on the same real link.
mkdir -p "$work/badtr" "$work/badawk"
printf '#!/bin/sh\n"%s" "$@"\nexit 1\n' "$(command -v tr)" > "$work/badtr/tr"
printf '#!/bin/sh\n"%s" "$@"\nexit 1\n' "$(command -v awk)" > "$work/badawk/awk"
chmod +x "$work/badtr/tr" "$work/badawk/awk"
if ! PATH="$work/badtr:$PATH" extract "$p-objcopy" "$p-nm" "$work/c.elf" &&
   extract "$p-objcopy" "$p-nm" "$work/c.elf" && ! PATH="$work/badawk:$PATH" got_ok "$WORDS" 5 "$SYMS"; then
    echo "toc-edit-pad: ok   the conversion refuses a tr or an awk that exits 1"
else
    echo "toc-edit-pad: FAIL tr/awk status controls"; status=1
fi

for n in 9 33 69 129; do
    gen $n > "$work/t$n.s"
    if ! "$p-as" -a64 -mcell "$work/t$n.s" -o "$work/t$n.o" 2> "$work/err.txt"; then
        echo "toc-edit-pad: FAIL n=$n does not assemble"; head -3 "$work/err.txt"; status=1; continue
    fi
    for perturb in "" 85 170; do
        label="n=$n MALLOC_PERTURB_=${perturb:-unset}"
        if ! MALLOC_PERTURB_=$perturb "$p-ld" -e live --gc-sections "$work/t$n.o" -o "$work/t.elf" 2> "$work/err.txt"; then
            echo "toc-edit-pad: FAIL $label does not link"; head -3 "$work/err.txt"; status=1; continue
        fi
        if ! extract "$p-objcopy" "$p-nm" "$work/t.elf"; then
            echo "toc-edit-pad: FAIL $label: could not read .got or symbols"; status=1
        elif got_ok "$WORDS" $n "$SYMS"; then
            echo "toc-edit-pad: ok   $label .got = $n entries, left unedited (no drop, no pad)"
        else
            echo "toc-edit-pad: FAIL $label .got is $WORDS"; status=1
        fi
    done
done

[ $status -eq 0 ] && echo "toc-edit-pad: PASS" || echo "toc-edit-pad: FAIL"
exit $status
