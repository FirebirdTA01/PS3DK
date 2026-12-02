#!/usr/bin/env bash
# On the SPU, <math.h> alone declares the SIMD math functions (sincosf4,
# sqrtf4, ...) as the platform math.h does, in C and C++, while the scalar
# library and M_PI keep working.  _PS3DK_MATH_NO_SIMDMATH opts out.  The
# PPU <math.h> is unchanged (no vector names).
#
# usage: spu-math-simdmath-test.sh [--ps3dev DIR]
set -u
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "spu-math-simdmath: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
sdk="${PS3DK:-$ps3dev/ps3dk}"
spucc="$ps3dev/spu/bin/spu-elf-gcc"
spuxx="$ps3dev/spu/bin/spu-elf-g++"
ppu="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
status=0
fail() { echo "spu-math-simdmath: FAIL: $*"; status=1; }
ok() { echo "spu-math-simdmath: ok   $*"; }
[ -x "$spucc" ] && [ -x "$spuxx" ] && [ -x "$ppu" ] || { fail "no compilers under $ps3dev"; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cat > "$work/m.c" <<'EOF'
#include <math.h>
vector float f(vector float x)
{
    vector float s, c;
    sincosf4(x, &s, &c);
    return s + c + sqrtf4(x) + (vector float){ (float)M_PI, 0, 0, 0 };
}
double g(double y) { return sin(y) + cos(y); }
EOF
cp "$work/m.c" "$work/m.cpp"

for std in -std=gnu99 -std=c11; do
    if "$spucc" $std -I"$sdk/spu/include" -O2 -Wall -Wextra -Werror -c "$work/m.c" -o "$work/m.o" > "$work/e.log" 2>&1; then
        ok "SPU C <math.h> declares sincosf4 ($std)"
    else
        fail "SPU C <math.h> ($std): $(grep -m1 -E 'error' "$work/e.log")"
    fi
done
for std in -std=c++98 -std=c++17; do
    if "$spuxx" $std -I"$sdk/spu/include" -O2 -Wall -Wextra -Werror -c "$work/m.cpp" -o "$work/m.o" > "$work/e.log" 2>&1; then
        ok "SPU C++ <math.h> declares sincosf4 ($std)"
    else
        fail "SPU C++ <math.h> ($std): $(grep -m1 -E 'error' "$work/e.log")"
    fi
done

# Opt-out control: the vector names must be gone, for this reason only.
"$spucc" -D_PS3DK_MATH_NO_SIMDMATH -I"$sdk/spu/include" -O2 -Wall -Werror -c "$work/m.c" -o "$work/n.o" > "$work/e.log" 2>&1
rc=$?
if [ "$rc" -eq 1 ] && grep -q "implicit declaration of function 'sincosf4'" "$work/e.log"; then
    ok "_PS3DK_MATH_NO_SIMDMATH leaves the scalar library alone"
else
    fail "_PS3DK_MATH_NO_SIMDMATH control: rc=$rc $(grep -m1 -E 'error' "$work/e.log")"
fi

# PPU <math.h> must not grow vector names.
printf '#include <math.h>\nint sincosf4;\ndouble g(double y) { return sin(y); }\n' > "$work/p.c"
for abi in "" -mlp64; do
    if "$ppu" $abi -I"$sdk/ppu/include" -O2 -Wall -Werror -c "$work/p.c" -o "$work/p.o" > "$work/e.log" 2>&1; then
        ok "PPU <math.h> declares no vector names (${abi:-ilp32})"
    else
        fail "PPU <math.h> (${abi:-ilp32}): $(grep -m1 -E 'error' "$work/e.log")"
    fi
done

[ "$status" -eq 0 ] && echo "spu-math-simdmath: PASS"
exit $status
