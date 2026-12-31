#!/usr/bin/env bash
# A bit-field read after a bit-field store and a byte store into the same
# word stays a read (GCC PR tree-optimization/128322; ppu 0107 and spu 0059
# of patches/*/gcc-16.x).
#
# In f() below the store to a.y covers the four bits that bf.x4 reads, so
# the result depends on v.  The GCC 16 branch after 16.2.0 cut that store
# short when it looked for the value of the read, took the read as covered
# by the byte stores alone and returned a constant: wrong code at -O1 and
# above, without any message.
#
# Rows compile f() for the PPU in both data models and for the SPU, at -O1,
# -O2 and -O3, and read the compiler's last tree dump: f must still read
# bf.x4 and must not return a number.  At -O0 nothing is folded: that row is
# the control that the reading finds the read.
#
# usage: sccvn-bitfield-store-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "sccvn-bitfield-store: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
cat > "$t/a.c" <<'C'
struct A { unsigned long long lo : 32, y : 19, rest : 13; };
struct BF { unsigned long long x0 : 4, x1 : 8, x2 : 31, x3 : 3, x4 : 4, x5 : 14; };
union U { unsigned char b[8]; struct A a; struct BF bf; };

__attribute__((noipa)) unsigned f(union U *p, unsigned v)
{
    p->b[6] = 209;
    p->a.y = v;
    p->b[5] = 39;
    return p->bf.x4;
}
C

# body FILE: the statements of f() in a tree dump.
body() { awk '/^unsigned int f \(/,/^}/' "$1"; }
judge() {   # judge FILE -> 0 when f reads bf.x4 and returns no number
    local b; b=$(body "$1"); [ -n "$b" ] || return 1
    printf '%s\n' "$b" | grep -Eq 'return [0-9]+;' && return 1
    printf '%s\n' "$b" | grep -q 'bf\.x4;' || return 1
    return 0
}

status=0
# The reading itself: a dump with the constant is refused, one with the read passes.
printf 'unsigned int f (union U * p, unsigned int v)\n{\n  p_3(D)->b[5] = 39;\n  return 15;\n}\n' > "$t/bad.dump"
printf 'unsigned int f (union U * p, unsigned int v)\n{\n  _2 = p_4(D)->bf.x4;\n  _9 = (unsigned int) _2;\n  return _9;\n}\n' > "$t/good.dump"
: > "$t/none.dump"
if judge "$t/bad.dump" || ! judge "$t/good.dump" || judge "$t/none.dump"; then
    echo "sccvn-bitfield-store: FAIL the reading does not tell the two dumps apart"; status=1
else
    echo "sccvn-bitfield-store: ok   reading controls (constant refused, empty dump refused, read accepted)"
fi

row() {   # row LABEL COMPILER FLAGS...
    local label=$1 cc=$2; shift 2
    { [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "sccvn-bitfield-store: FAIL $label: no compiler $cc"; status=1; return; }
    if ! "$cc" "$@" -S -o "$t/a.s" -fdump-tree-optimized="$t/a.dump" "$t/a.c" 2> "$t/err.txt"; then
        echo "sccvn-bitfield-store: FAIL $label: compile"; head -3 "$t/err.txt"; status=1; return
    fi
    if judge "$t/a.dump"; then echo "sccvn-bitfield-store: ok   $label"
    else echo "sccvn-bitfield-store: FAIL $label: $(body "$t/a.dump" | grep -E 'return|bf\.x4' | sed 's/^ *//' | tr '\n' ' ')"; status=1; fi
}
ppu="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"; spu="$ps3dev/spu/bin/spu-elf-gcc"
for opt in -O0 -O1 -O2 -O3; do
    row "ppu ilp32 $opt" "$ppu" $opt
    row "ppu lp64 $opt" "$ppu" -mlp64 $opt
    row "spu $opt" "$spu" $opt
done
[ $status -eq 0 ] && echo "sccvn-bitfield-store: PASS"
exit $status
