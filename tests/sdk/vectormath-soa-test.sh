#!/usr/bin/env bash
# vectormath-soa-test.sh - every vector math entry point compiles, alone and
# together, as C and C++, for the PPU (ILP32 and LP64) and the SPU, with
# -Wall -Wextra -Werror.  The repo's vectormath/ trees are laid over the
# installed ones (only that directory), so the test checks this checkout's
# headers against the installed toolchain and the rest of the installed SDK.
#
# Compile coverage only: tests/regression/vectormath-soa runs the values.
#
# usage: vectormath-soa-test.sh [--ps3dev DIR]
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done
if [ -z "$ps3dev" ]; then
    echo "vectormath-soa: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi
sdk="${PS3DK:-$ps3dev/ps3dk}"
ppu="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
spu="$ps3dev/spu/bin/spu-elf-gcc"
status=0; n=0
fail() { echo "vectormath-soa: FAIL: $*"; status=1; }
ok() { echo "vectormath-soa: ok   $*"; }
{ [ -x "$ppu" ] || [ -x "$ppu.exe" ]; } && { [ -x "$spu" ] || [ -x "$spu.exe" ]; } \
    || { fail "no compilers under $ps3dev"; exit 1; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Overlay: installed vectormath/ then this checkout's on top.
for side in ppu spu; do
    src=$root/sdk/include; [ $side = spu ] && src=$root/sdk/include-spu
    mkdir -p "$work/$side"
    [ -d "$sdk/$side/include/vectormath" ] && cp -R "$sdk/$side/include/vectormath" "$work/$side/"
    cp -R "$src/vectormath" "$work/$side/"
done

# The entry points.  vec_*.h, mat_*.h and quat_*.h are pieces the umbrella
# headers include in order; they are not meant to be included alone.
C_HDRS="vectormath_aos.h vectormath_aos_v.h vectormath_soa.h vectormath_soa_v.h"
CPP_HDRS="vectormath_aos.h vectormath_soa.h"

# compile SIDE ABI LANG FILE LABEL
compile() {
    local side=$1 abi=$2 lang=$3 file=$4 label=$5 cc std
    cc=$ppu; [ $side = spu ] && cc=$spu
    std=-std=c11; [ $lang = c++ ] && std=-std=c++17
    n=$((n + 1))
    if "$cc" $abi -x $lang $std -O2 -Wall -Wextra -Werror -I"$work/$side" -I"$sdk/$side/include" \
            -c "$file" -o "$work/o.o" > "$work/e.log" 2>&1; then
        ok "$side${abi:+ $abi} $lang: $label"
    else
        fail "$side${abi:+ $abi} $lang: $label: $(grep -m1 -E 'error' "$work/e.log")"
    fi
}

targets() {   # prints "side abi" pairs
    echo "ppu -"; echo "ppu -mlp64"; echo "spu -"
}

# Each C entry point alone, as C and as C++ (C callers include them from C++ too).
for h in $C_HDRS; do
    printf '#include <vectormath/c/%s>\nint vm_tu_not_empty;\n' "$h" > "$work/one.c"
    while read -r side abi; do
        [ "$abi" = - ] && abi=
        compile $side "$abi" c "$work/one.c" "c/$h alone"
        compile $side "$abi" c++ "$work/one.c" "c/$h alone"
    done < <(targets)
done
for h in $CPP_HDRS; do
    printf '#include <vectormath/cpp/%s>\nint vm_tu_not_empty;\n' "$h" > "$work/one.cpp"
    while read -r side abi; do
        [ "$abi" = - ] && abi=
        compile $side "$abi" c++ "$work/one.cpp" "cpp/$h alone"
    done < <(targets)
done

# Coexistence: all four C APIs in one TU, in both orders, using each.
use='VmathVector3 a; vmathV3MakeFromElems(&a, 1, 2, 3);
VmathSoaVector3 s; vmathSoaV3MakeFromAos(&s, &a);
VmathSoaVector3 t = vmathSoaV3MakeFromAos_V(vmathV3MakeFromElems_V(4, 5, 6));
vec_float4 d = vmathSoaV3Dot(&s, &s) * vmathSoaV3Dot_V(t, t);
VmathMatrix4 m; vmathM4MakeIdentity(&m); VmathSoaMatrix4 sm; vmathSoaM4MakeFromAos(&sm, &m);
VmathSoaQuat q = vmathSoaQMakeIdentity_V(); (void)q; (void)sm; return d;'
for order in "aos aos_v soa soa_v" "soa_v soa aos_v aos"; do
    : > "$work/both.c"
    for k in $order; do echo "#include <vectormath/c/vectormath_$k.h>" >> "$work/both.c"; done
    printf 'vec_float4 vm_use(void) {\n%s\n}\n' "$use" >> "$work/both.c"
    while read -r side abi; do
        [ "$abi" = - ] && abi=
        compile $side "$abi" c "$work/both.c" "C AoS+AoS_v+SoA+SoA_v ($order)"
        compile $side "$abi" c++ "$work/both.c" "C AoS+AoS_v+SoA+SoA_v ($order)"
    done < <(targets)
done
# C++ AoS and SoA together, both orders, plus the C APIs in the same TU.
for order in "aos soa" "soa aos"; do
    : > "$work/both.cpp"
    for k in $order; do echo "#include <vectormath/cpp/vectormath_$k.h>" >> "$work/both.cpp"; done
    echo '#include <vectormath/c/vectormath_soa.h>' >> "$work/both.cpp"
    cat >> "$work/both.cpp" <<'CPP'
using namespace Vectormath;
float vm_use(const Aos::Vector3 &a, const Aos::Vector3 &b)
{
    Soa::Vector3 s(a, b, a, b);
    Soa::Vector3 c(s);           // implicit copy
    c = cross(s, Soa::Vector3(b, a, b, a));
    Aos::Vector3 r0, r1, r2, r3; c.get4Aos(r0, r1, r2, r3);
    Soa::Quat q = Soa::Quat::identity(); Soa::Matrix4 m = Soa::Matrix4::identity(); (void)q; (void)m;
    return dot(r0, r1);
}
CPP
    while read -r side abi; do
        [ "$abi" = - ] && abi=
        compile $side "$abi" c++ "$work/both.cpp" "C++ AoS+SoA ($order) + C SoA"
    done < <(targets)
done

# SPU compiles with both trees on the include path, in both orders.  In-tree
# SPU libraries list the PPU include directory first; each PPU header with an
# SPU twin must then send the compile on to the SPU header (#include_next).
spu_order() {   # LANG FILE LABEL FIRST SECOND
    local lang=$1 file=$2 label=$3 std=-std=c11
    [ $lang = c++ ] && std=-std=c++17
    n=$((n + 1))
    if "$spu" -x $lang $std -O2 -Wall -Wextra -Werror -I"$work/$4" -I"$work/$5" -I"$sdk/spu/include" \
            -c "$file" -o "$work/o.o" > "$work/e.log" 2>&1; then
        ok "spu $lang: $label ($4 dir first)"
    else
        fail "spu $lang: $label ($4 dir first): $(grep -m1 -E 'error' "$work/e.log")"
    fi
}
for h in vectormath_aos_v.h vectormath_soa.h vectormath_soa_v.h; do
    printf '#include <vectormath/c/%s>\nint vm_tu_not_empty;\n' "$h" > "$work/ord.c"
    for first in ppu spu; do
        second=spu; [ $first = spu ] && second=ppu
        spu_order c "$work/ord.c" "c/$h" $first $second
        spu_order c++ "$work/ord.c" "c/$h" $first $second
    done
done
printf '#include <vectormath/cpp/vectormath_soa.h>\nint vm_tu_not_empty;\n' > "$work/ord.cpp"
for first in ppu spu; do
    second=spu; [ $first = spu ] && second=ppu
    spu_order c++ "$work/ord.cpp" "cpp/vectormath_soa.h" $first $second
done

if [ "$status" -eq 0 ]; then echo "vectormath-soa: PASS ($n compiles)"; else echo "vectormath-soa: FAIL"; fi
exit $status
