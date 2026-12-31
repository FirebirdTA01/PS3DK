#!/usr/bin/env bash
# An atomic builtin whose result goes back into its own value operand or into
# the pointer it was called through (ppu 0109 and spu 0061 of
# patches/*/gcc-16.x).
#
#     x = __atomic_fetch_add (&m, x, __ATOMIC_SEQ_CST);
#     p = (T *) __atomic_fetch_add (p, 1, __ATOMIC_SEQ_CST);
#
# The expanders of both back ends loaded the old value into the result
# register first.  When that register also held x, the operation saw the old
# value twice (old + old stored); when it held the address, the store went
# through the loaded value.  Wrong code at -O1 and above: on the SPU for the
# six fetch_ operations in every size, on the PPU for them with an 8 byte
# value in both data models, and with -mlp64 for every operation, exchange
# and compare-and-swap on the pointer form.
#
# The file below has every operation in sizes 1, 2, 4 and 8 in both forms
# (v_: into the value, a_: into the pointer).  Two readings per compile:
#   value    the compiler's first RTL dump: no v_ function may hold a binary
#            operation that takes one register twice;
#   address  the assembly (PPU): no load-and-reserve may load into the
#            register it addresses through.
# At -O0 x lives in memory and nothing overlaps: those rows only show that
# the file compiles.  The readings themselves are checked on written samples.
#
# usage: atomic-result-overlap-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "atomic-result-overlap: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT

ctype() { case $1 in 1) echo "unsigned char" ;; 2) echo "unsigned short" ;; 4) echo "unsigned int" ;; 8) echo "unsigned long long" ;; esac; }
{
    echo "typedef __UINTPTR_TYPE__ up;"
    for s in 1 2 4 8; do
        T=$(ctype $s); echo "$T m$s[2];"
        for op in fetch_add fetch_sub fetch_and fetch_or fetch_xor fetch_nand add_fetch sub_fetch and_fetch or_fetch xor_fetch nand_fetch; do
            echo "__attribute__((noipa)) $T v_${op}_$s($T x, int n) { for (int i = 0; i < n; i++) x = __atomic_$op(&m$s[0], x, 5); return x; }"
            echo "static inline up a1_${op}_$s($T *p) { return (up)__atomic_$op(p, 1, 5); }"
            echo "__attribute__((noipa)) up a_${op}_$s(up x, int n) { for (int i = 0; i < n; i++) x = a1_${op}_$s(($T *)x); return x; }"
        done
        echo "__attribute__((noipa)) $T v_exchange_$s($T x, int n) { for (int i = 0; i < n; i++) x = __atomic_exchange_n(&m$s[0], x, 5); return x; }"
        echo "static inline up a1_exchange_$s($T *p) { return (up)__atomic_exchange_n(p, ($T)7, 5); }"
        echo "__attribute__((noipa)) up a_exchange_$s(up x, int n) { for (int i = 0; i < n; i++) x = a1_exchange_$s(($T *)x); return x; }"
        echo "__attribute__((noipa)) $T v_casnew_$s($T x, int n) { for (int i = 0; i < n; i++) x = __sync_val_compare_and_swap(&m$s[0], ($T)22, x); return x; }"
        echo "__attribute__((noipa)) $T v_casold_$s($T x, int n) { for (int i = 0; i < n; i++) x = __sync_val_compare_and_swap(&m$s[0], x, ($T)22); return x; }"
        echo "static inline up a1_cas_$s($T *p) { return (up)__sync_val_compare_and_swap(p, ($T)22, ($T)7); }"
        echo "__attribute__((noipa)) up a_cas_$s(up x, int n) { for (int i = 0; i < n; i++) x = a1_cas_$s(($T *)x); return x; }"
    done
} > "$t/a.c"

# value DUMP: the v_ functions with a binary operation on one register twice.
value() {
    awk '
    function regno(s) { sub(/^[ \t]*/, "", s); sub(/^\(subreg:[A-Z]+ /, "", s); if (s !~ /^\(reg/) return ""
                        sub(/^\(reg[^ ]* /, "", s); sub(/[^0-9].*/, "", s); return s }
    /^;; Function / { fn = $3; next }
    { if (fn ~ /^v_/ && prev ~ /\((plus|minus|and|ior|xor|mult):[A-Z]+ \((subreg|reg)/) {
          a = prev; sub(/.*\((plus|minus|and|ior|xor|mult):[A-Z]+ /, "", a); a = regno(a); b = regno($0)
          if (a != "" && a == b && !(fn in seen)) { seen[fn] = 1; print fn }
      }
      prev = $0 }' "$1"
}
# address ASM: the functions with a load-and-reserve into its own address register.
address() {
    awk '
    /^[A-Za-z_][A-Za-z_0-9]*:[ \t]*$/ { fn = $1; sub(":", "", fn); next }
    { line = $0; gsub(/^[ \t]+/, "", line); n = split(line, w, /[ \t,()]+/)
      if (w[1] ~ /^l[bhwd]arx$/ && (w[2] == w[4] || (w[3] != "0" && w[2] == w[3])) && !(fn in seen)) { seen[fn] = 1; print fn } }' "$1"
}
functions() { grep -c '^;; Function [va]_' "$1"; }   # the 116 that are read

status=0
# The readings: a written fault must be found, the repaired form must not.
printf ';; Function v_x (v_x, funcdef_no=0)\n(insn 1 (set (reg:SI 145)\n        (and:SI (reg/v:SI 141 [ x ])\n            (reg/v:SI 141 [ x ])))\n' > "$t/bad.dump"
printf ';; Function v_y (v_y, funcdef_no=0)\n(insn 1 (set (reg:HI 145)\n        (plus:HI (subreg:HI (reg/v:QI 141 [ x ]) 0)\n            (subreg:HI (reg/v:QI 141 [ x ]) 0)))\n' >> "$t/bad.dump"
printf ';; Function v_x (v_x, funcdef_no=0)\n(insn 1 (set (reg:SI 145)\n        (and:SI (reg:SI 150)\n            (reg/v:SI 141 [ x ])))\n;; Function a_z (a_z, funcdef_no=1)\n(insn 1 (set (reg:SI 145)\n        (plus:SI (reg:SI 150)\n            (reg:SI 150)))\n' > "$t/good.dump"
printf 'a_x:\n\tsync\n\tldarx 3,0,3\n\tstdcx. 9,0,3\na_w:\n\tlwarx 9,9,10\n' > "$t/bad.s"
printf 'a_x:\n\tsync\n\tmr 9,3\n\tldarx 3,0,9\n\tstdcx. 10,0,9\n' > "$t/good.s"
if [ "$(value "$t/bad.dump" | tr '\n' ' ')" = "v_x v_y " ] && [ -z "$(value "$t/good.dump")" ] \
   && [ "$(address "$t/bad.s" | tr '\n' ' ')" = "a_x a_w " ] && [ -z "$(address "$t/good.s")" ]; then
    echo "atomic-result-overlap: ok   reading controls (written faults found, repaired forms and other functions accepted)"
else
    echo "atomic-result-overlap: FAIL the readings do not tell the written samples apart"; status=1
fi

row() {   # row LABEL KIND COMPILER FLAGS...
    local label=$1 kind=$2 cc=$3 v a n; shift 3
    { [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "atomic-result-overlap: FAIL $label: no compiler $cc"; status=1; return; }
    if ! "$cc" "$@" -w -S -o "$t/a.s" -fdump-rtl-expand="$t/a.dump" "$t/a.c" 2> "$t/err.txt"; then
        echo "atomic-result-overlap: FAIL $label: compile"; head -3 "$t/err.txt"; status=1; return
    fi
    n=$(functions "$t/a.dump")
    [ "$n" -eq 116 ] || { echo "atomic-result-overlap: FAIL $label: the dump has $n of the 116 functions"; status=1; return; }
    v=$(value "$t/a.dump" | tr '\n' ' '); a=
    [ "$kind" = ppu ] && a=$(address "$t/a.s" | tr '\n' ' ')
    if [ -z "$v$a" ]; then echo "atomic-result-overlap: ok   $label (116 functions)"
    else echo "atomic-result-overlap: FAIL $label: value form: ${v:-none}; pointer form: ${a:-none}"; status=1; fi
}
ppu="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"; spu="$ps3dev/spu/bin/spu-elf-gcc"
for opt in -O0 -O1 -O2 -O3; do
    row "ppu ilp32 $opt" ppu "$ppu" $opt
    row "ppu lp64 $opt" ppu "$ppu" -mlp64 $opt
    row "spu $opt" spu "$spu" $opt
done
[ $status -eq 0 ] && echo "atomic-result-overlap: PASS"
exit $status
