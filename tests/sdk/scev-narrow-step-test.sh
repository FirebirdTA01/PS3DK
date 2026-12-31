#!/usr/bin/env bash
# A counter of unsigned char that steps down keeps its values (GCC PR
# tree-optimization/125291; the fixed commit of the GCC 16 branch has the
# repair, GCC 16.1.0 needed ppu 0106 and spu 0058).
#
# In the loop below `bits` goes 6, 4, 2, 0 by `bits -= 2`.  GCC 16.1 took
# the step of that narrow unsigned counter as +254 after the conversion to
# int, so value-range propagation saw 6, 260, 514, kept only 6 and replaced
# `byte >> bits` by `byte >> 6`: wrong code at -O2 and -O3, in ordinary
# scalar code.  A program with such a loop gives wrong results without any
# message.
#
# Rows compile the loop for the PPU in both data models and for the SPU, at
# -O2 and -O3, and read the compiler's last tree dump: the shift of the byte
# must be by a variable, never by the constant 6.  At -O1 the fault did not
# occur: that row is the control that the reading finds a variable shift.
#
# usage: scev-narrow-step-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "scev-narrow-step: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
cat > "$t/a.c" <<'C'
unsigned int in_at, in_end, out_n, out_end;
char in_bytes[] = { 21, 0x7f };

__attribute__((noipa)) void unpack(void)
{
    unsigned char bits = 0, byte;
    out_n = (short)out_n;
    in_end = out_n;
    out_end = out_n * 2;
    out_n = bits = 0;
    while (in_at < in_end && out_n < out_end) {
        if (!bits) {
            byte = in_bytes[in_at++];
            bits = 8;
        }
        bits -= 2;
        if (!(byte >> bits & 3))
            out_n++;
    }
}
C

# shifts FILE: the right shifts in unpack() of a tree dump, one per line.
shifts() { awk '/^void unpack/,/^}/' "$1" | grep '>>' | sed 's/^ *//'; }

status=0
# The reading itself: a dump with the constant shift is refused, one with a variable shift passes.
printf 'void unpack ()\n{\n  _9 = _7 >> 6;\n}\n' > "$t/bad.dump"
printf 'void unpack ()\n{\n  _9 = _7 >> prephitmp_72;\n}\n' > "$t/good.dump"
judge() {   # judge FILE -> 0 when every shift is by a variable and there is one
    local s; s=$(shifts "$1"); [ -n "$s" ] || return 1
    printf '%s\n' "$s" | grep -Eq '>> [0-9]+;' && return 1
    return 0
}
if judge "$t/bad.dump" || ! judge "$t/good.dump" || { : > "$t/none.dump"; judge "$t/none.dump"; }; then
    echo "scev-narrow-step: FAIL the reading does not tell the two dumps apart"; status=1
else
    echo "scev-narrow-step: ok   reading controls (constant shift refused, no shift refused, variable shift accepted)"
fi

row() {   # row LABEL COMPILER FLAGS...
    local label=$1 cc=$2; shift 2
    { [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "scev-narrow-step: FAIL $label: no compiler $cc"; status=1; return; }
    if ! "$cc" "$@" -S -o "$t/a.s" -fdump-tree-optimized="$t/a.dump" "$t/a.c" 2> "$t/err.txt"; then
        echo "scev-narrow-step: FAIL $label: compile"; head -3 "$t/err.txt"; status=1; return
    fi
    if judge "$t/a.dump"; then echo "scev-narrow-step: ok   $label"
    else echo "scev-narrow-step: FAIL $label: $(shifts "$t/a.dump" | tr '\n' ' ')"; status=1; fi
}
ppu="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"; spu="$ps3dev/spu/bin/spu-elf-gcc"
for opt in -O1 -O2 -O3; do
    row "ppu ilp32 $opt" "$ppu" $opt
    row "ppu lp64 $opt" "$ppu" -mlp64 $opt
    row "spu $opt" "$spu" $opt
done
[ $status -eq 0 ] && echo "scev-narrow-step: PASS"
exit $status
