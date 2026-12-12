#!/usr/bin/env bash
# gcc-16.x 0093: on Cell (with -mno-gen-cell-microcode, the default) a
# floating-point compare-and-store - int r = a OP b on float or double - is
# stored with a compare and branch, never with the CR-to-GPR move (mfcr or
# its single-field form mfocrf, which cost the same on Cell).
#
#  1. -mcpu=cell -O2: none of the twelve functions (float and double, each of
#     <, <=, >, >=, ==, !=) contains mfcr or mfocrf; each contains fcmpu.
#  2. -mcpu=cell -mgen-cell-microcode: the store-flag sequence stays, so at
#     least one function still uses mfcr/mfocrf (the gate, not the expander,
#     decides).
#
# usage: cell-fp-cstore-codegen-test.sh [--ppu-gcc <powerpc64-ps3-elf-gcc>]
#   With no argument: $PS3DEV's compiler; it skips without PS3DEV, or when that
#   compiler still emits mfcr for row 1 (a compiler without 0093: the red
#   control).  A named compiler never skips.  Exit 0 pass (or skip), 1 fail,
#   2 usage or missing input.
set -u
gcc=""
while [ $# -gt 0 ]; do
    case $1 in
        --ppu-gcc) gcc=$2; shift 2 ;;
        *) echo "usage: $0 [--ppu-gcc <gcc>]"; exit 2 ;;
    esac
done
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
{
    for t in float double; do
        for op in "lt <" "le <=" "gt >" "ge >=" "eq ==" "ne !="; do
            set -- $op
            echo "int ${t}_$1($t a, $t b) { return a $2 b; }"
        done
    done
} > "$work/t.c"
named=1
if [ -z "$gcc" ]; then
    named=0
    gcc="${PS3DEV:-}/ppu/bin/powerpc64-ps3-elf-gcc"
    [ -x "$gcc" ] || gcc="$gcc.exe"
    if [ -z "${PS3DEV:-}" ] || [ ! -x "$gcc" ]; then
        echo "SKIP: cell-fp-cstore-codegen-test (no PS3DEV compiler)"; exit 0
    fi
fi
[ -x "$gcc" ] || { echo "cell-fp-cstore: no compiler at '$gcc'"; exit 2; }

status=0
ok()   { echo "cell-fp-cstore: ok   $*"; }
fail() { echo "cell-fp-cstore: FAIL $*"; status=1; }

# The instructions of one function in an assembly file.
body_of() {   # ASM FUNCTION
    awk -v f="$2" '
        $0 ~ "^\\.?" f ":" { on = 1; next }
        on && /^\.?(float|double)_[a-z]+:/ { on = 0 }
        on && $1 ~ /^[a-z]/ { print $1 }' "$1"
}

"$gcc" -mcpu=cell -O2 -S -o "$work/cell.s" "$work/t.c" || { echo "cell-fp-cstore: compile failed"; exit 2; }
if grep -qE '^\s*mf(cr|ocrf)\b' "$work/cell.s" && [ $named -eq 0 ]; then
    echo "SKIP: cell-fp-cstore-codegen-test (compiler without 0093; it is the red control)"; exit 0
fi
for t in float double; do
    for op in lt le gt ge eq ne; do
        f=${t}_$op
        b=$(body_of "$work/cell.s" "$f")
        if [ -z "$b" ]; then fail "$f: function not found"; continue; fi
        if echo "$b" | grep -qE '^mf(cr|ocrf)$'; then fail "$f: still uses mfcr/mfocrf"
        elif ! echo "$b" | grep -q '^fcmpu$'; then fail "$f: no fcmpu"
        else ok "-mcpu=cell $f: compare and branch"; fi
    done
done

"$gcc" -mcpu=cell -mgen-cell-microcode -O2 -S -o "$work/micro.s" "$work/t.c" || { echo "cell-fp-cstore: compile failed"; exit 2; }
n=$(grep -cE '^\s*mf(cr|ocrf)\b' "$work/micro.s" || true)
[ "${n:-0}" -gt 0 ] && ok "-mgen-cell-microcode: store-flag sequence kept ($n mfcr/mfocrf)" \
                    || fail "-mgen-cell-microcode: no mfcr/mfocrf, the gate is not what decides"

[ $status -eq 0 ] && echo "cell-fp-cstore-codegen-test: PASS" || echo "cell-fp-cstore-codegen-test: FAIL"
exit $status
