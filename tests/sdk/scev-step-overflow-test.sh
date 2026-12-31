#!/usr/bin/env bash
# The value after a loop is not computed from a step that overflowed (GCC PR
# tree-optimization/128482; ppu 0108 and spu 0060 of patches/*/gcc-16.x).
#
# In f() below b takes a step of INT_MIN once, from 5, which does not
# overflow, and d is a constant minus b.  The compiler added the steps of
# such a recurrence up without limit; the repair of PR125652 gave up when
# the sum overflowed, but not on the way a constant minus a recurrence
# takes.  f(2) then returned -15 where 2147483633 is right: wrong code at
# -O1 and above, without any message.
#
# Rows compile f() for the PPU in both data models and for the SPU, at -O1,
# -O2 and -O3, and read the compiler's last tree dump: f must not return a
# number.  At -O0 nothing is folded: that row is the control that the
# reading finds a return of a variable.
#
# usage: scev-step-overflow-test.sh [--ps3dev DIR]
# Skips without PS3DEV.  Exit 0 pass (or skip), 1 fail, 2 usage.
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
[ -n "$ps3dev" ] || { echo "scev-step-overflow: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
t=$(mktemp -d) || exit 1
trap 'rm -rf "$t"' EXIT
cat > "$t/a.c" <<'C'
__attribute__((noipa)) int f(int n)
{
    int b = 5, d = 0, k = 0;
    for (;;) {
        d = -10 - b;
        if (++k >= n)
            break;
        b += -2147483647 - 1;
    }
    return d;
}
C

# returns FILE: the return statements of f() in a tree dump, one per line.
returns() { awk '/^int f \(/,/^}/' "$1" | grep 'return' | sed 's/^ *//'; }
judge() {   # judge FILE -> 0 when f returns something and never a number
    local r; r=$(returns "$1"); [ -n "$r" ] || return 1
    printf '%s\n' "$r" | grep -Eq 'return -?[0-9]+;' && return 1
    return 0
}

status=0
# The reading itself: a dump with the constant is refused, one with a variable passes.
printf 'int f (int n)\n{\n  return -15;\n}\n' > "$t/bad.dump"
printf 'int f (int n)\n{\n  return d_13;\n}\n' > "$t/good.dump"
: > "$t/none.dump"
if judge "$t/bad.dump" || ! judge "$t/good.dump" || judge "$t/none.dump"; then
    echo "scev-step-overflow: FAIL the reading does not tell the two dumps apart"; status=1
else
    echo "scev-step-overflow: ok   reading controls (constant refused, empty dump refused, variable accepted)"
fi

row() {   # row LABEL COMPILER FLAGS...
    local label=$1 cc=$2; shift 2
    { [ -x "$cc" ] || [ -x "$cc.exe" ]; } || { echo "scev-step-overflow: FAIL $label: no compiler $cc"; status=1; return; }
    if ! "$cc" "$@" -S -o "$t/a.s" -fdump-tree-optimized="$t/a.dump" "$t/a.c" 2> "$t/err.txt"; then
        echo "scev-step-overflow: FAIL $label: compile"; head -3 "$t/err.txt"; status=1; return
    fi
    if judge "$t/a.dump"; then echo "scev-step-overflow: ok   $label"
    else echo "scev-step-overflow: FAIL $label: $(returns "$t/a.dump" | tr '\n' ' ')"; status=1; fi
}
ppu="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"; spu="$ps3dev/spu/bin/spu-elf-gcc"
for opt in -O0 -O1 -O2 -O3; do
    row "ppu ilp32 $opt" "$ppu" $opt
    row "ppu lp64 $opt" "$ppu" -mlp64 $opt
    row "spu $opt" "$spu" $opt
done
[ $status -eq 0 ] && echo "scev-step-overflow: PASS"
exit $status
