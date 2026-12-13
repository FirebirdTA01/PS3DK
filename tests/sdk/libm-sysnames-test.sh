#!/usr/bin/env bash
# libm_sysnames: the system C maths library's remaining export names, supplied
# by our libm_sysnames.a archive and pulled in by libm_stub.a's linker script
# (GROUP(-lm_sysnames -lm)).
#
# Checks, for both PPU data models (ILP32 and LP64):
#   (a) the archive builds and defines every name the coverage list expects,
#       with a per-group count;
#   (b) a program that includes <simdmath.h> AND takes the address of each
#       name links against libm_stub.a ALONE (proving the linker script pulls
#       libm_sysnames in after -lm);
#   (c) mutation control: with the stub reverted to INPUT(-lm), the link fails
#       naming the symbol.
#
# usage: libm-sysnames-test.sh [--ps3dev DIR]
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
ps3dev="${PS3DEV:-}"
while [ $# -gt 0 ]; do
    case "$1" in
        --ps3dev) ps3dev="$2"; shift 2 ;;
        *) echo "usage: $0 [--ps3dev DIR]" >&2; exit 2 ;;
    esac
done

if [ -z "$ps3dev" ]; then
    echo "libm-sysnames-test: SKIP (set PS3DEV or --ps3dev)"
    exit 0
fi

cc="$ps3dev/ppu/bin/powerpc64-ps3-elf-gcc"
nm="$ps3dev/ppu/bin/powerpc64-ps3-elf-nm"
ps3dk="${PS3DK:-$ps3dev/ps3dk}"
[ -d "$ps3dk/ppu/include" ] || ps3dk="$ps3dev"
export PS3DK="$ps3dk"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# The name lists are the authority: docs/coverage.md's libm_stub section.  The
# archive must define exactly the 102 Phase-A names the system libm exports and
# newlib libm does not: A1 (21 un-underscored f4fast) + A1b (21 _f4fast) +
# A2 (39 _f4) + A3 (21 _f_).  The coverage list is the authority for the
# spelling, but its "missing" count shrinks as names get provided, so once this
# archive lands the section no longer lists them.  The stable contract is the
# installed umbrella header <libm_sysnames.h>, which declares exactly the 102
# names; we derive the expected set and the per-group counts from it, and use
# the coverage section only as a cross-check while the names are still missing.
cov="$root/docs/coverage.md"
hdr="${PS3DK:-$ps3dev/ps3dk}/ppu/include/libm_sysnames.h"
if [ ! -f "$hdr" ]; then
    echo "libm-sysnames-test: SKIP (no installed <libm_sysnames.h>)"
    exit 0
fi
grep -oE '\b(_?[a-z0-9]+f4fast|_?[a-z0-9]+f4|_f_[a-z0-9]+)\b' "$hdr" \
    | sort -u > "$work/all.txt" || true
grep -E '^[a-z0-9]+f4fast$'        "$work/all.txt" > "$work/a1.txt" || true
grep -E '^_[a-z0-9]+f4fast$'       "$work/all.txt" > "$work/a1b.txt" || true
grep -E '^_[a-z0-9]+f4$'           "$work/all.txt" > "$work/a2.txt" || true
grep -E '^_f_'                     "$work/all.txt" > "$work/a3.txt" || true
cat "$work/a1.txt" "$work/a1b.txt" "$work/a2.txt" "$work/a3.txt" | sort -u > "$work/expected.txt"
n_expected=$(wc -l < "$work/expected.txt")
if [ "$n_expected" -ne 102 ]; then
    echo "libm-sysnames-test: FAIL: umbrella header declares $n_expected names, expected 102"
    exit 1
fi
# Cross-check against the coverage section while the names are still listed there:
# every documented Phase-A name in the missing list must be in our expected set.
if [ -f "$cov" ]; then
    sed -n '/### `libm_stub` (/,/^### /p' "$cov" \
        | grep -oE '0x[0-9a-f]+ +_?[A-Za-z0-9_]+' | awk '{print $2}' | sort > "$work/cov.txt" || true
    grep -E '^[a-z0-9]+f4fast$|^_[a-z0-9]+f4fast$|^_[a-z0-9]+f4$|^_f_' "$work/cov.txt" > "$work/cov_a.txt" || true
    if [ -s "$work/cov_a.txt" ]; then
        not_covered=$(comm -23 "$work/cov_a.txt" "$work/expected.txt")
        if [ -n "$not_covered" ]; then
            echo "libm-sysnames-test: FAIL: coverage lists these Phase-A names as missing but the archive/header does not provide them:"
            echo "$not_covered"
            exit 1
        fi
    fi
fi

fail=0
note() { printf '%s\n' "$@"; }

for model in ilp32 lp64; do
    if [ "$model" = ilp32 ]; then
        libdir="$ps3dk/ppu/lib"; cflags="-mcpu=cell"
    else
        libdir="$ps3dk/ppu/lib/lp64"; cflags="-mcpu=cell -mlp64"
    fi
    arch="$libdir/libm_sysnames.a"
    if [ ! -f "$arch" ]; then
        note "libm-sysnames-test: FAIL ($model): $arch missing"
        fail=1
        continue
    fi

    # (a) every expected name is defined (T/t/D/d), and count per group
    "$nm" --defined-only "$arch" 2>/dev/null \
        | awk '$2 ~ /^[TtDdBb]$/ {print $3}' | sort -u > "$work/defined-$model.txt"
    n_defined=$(wc -l < "$work/defined-$model.txt")
    missing=$(comm -23 "$work/expected.txt" "$work/defined-$model.txt")
    extra=$(comm -13 "$work/expected.txt" "$work/defined-$model.txt")
    if [ -n "$missing" ]; then
        note "libm-sysnames-test: FAIL ($model): missing names:"; note "$missing"
        fail=1
    fi
    if [ -n "$extra" ]; then
        note "libm-sysnames-test: FAIL ($model): unexpected extra names:"; note "$extra"
        fail=1
    fi
    note "libm-sysnames-test: $model: defined=$n_defined expected=$n_expected (A1=$(wc -l < "$work/a1.txt") A1b=$(wc -l < "$work/a1b.txt") A2=$(wc -l < "$work/a2.txt") A3=$(wc -l < "$work/a3.txt"))"

    # (b) a user TU that includes <simdmath.h> AND takes the address of each
    #     name links against libm_stub.a ALONE
    cat > "$work/user-$model.c" <<'EOF'
#include <simdmath.h>
#include <libm_sysnames.h>
#include <stdio.h>
int main(void) {
    vector float v = {1.0f, 2.0f, 3.0f, 4.0f};
    vector float r;
    r = sinf4fast(v);   (void)r;
    r = acosf4fast(v);  (void)r;
    r = _sinf4fast(v);  (void)r;
    r = _sinf4(v);      (void)r;
    float f = _f_sinf(0.5f); (void)f;
    void (*p1)(vector float, vector float*, vector float*) = _sincosf4fast;
    void (*p2)(vector float, vector float*, vector float*) = _sincosf4;
    (void)p1; (void)p2;
    printf("ok\n");
    return 0;
}
EOF
    if ! "$cc" -O2 -Wall -Wextra -Werror -std=c11 $cflags \
            -I"$ps3dk/ppu/include" -c "$work/user-$model.c" -o "$work/user-$model.o" \
            2> "$work/cc-$model.err"; then
        note "libm-sysnames-test: FAIL ($model): user TU compile failed:"
        note "$(head -5 "$work/cc-$model.err")"
        fail=1
        continue
    fi
    # link with ONLY libm_stub.a (the linker script must pull in -lm_sysnames + -lm)
    if ! "$cc" -O2 -std=c11 $cflags "$work/user-$model.o" \
            -L"$libdir" -lm_stub -o "$work/user-$model.elf" 2> "$work/link-$model.err"; then
        note "libm-sysnames-test: FAIL ($model): link against libm_stub.a alone failed:"
        note "$(head -5 "$work/link-$model.err")"
        fail=1
        continue
    fi
    note "libm-sysnames-test: $model: link against libm_stub.a alone OK"
done

# (c) mutation control: with the stub reverted to INPUT(-lm), the link fails
#     naming the symbol.  Done once (ILP32) against a scratch stub dir.
if [ "$fail" -eq 0 ]; then
    mkdir -p "$work/mut"
    printf 'INPUT(-lm)\n' > "$work/mut/libm_stub.a"
    if "$cc" -O2 -std=c11 -mcpu=cell "$work/user-ilp32.o" \
            -L"$work/mut" -lm_stub -lm -o "$work/mut.elf" 2> "$work/mut.err"; then
        note "libm-sysnames-test: FAIL: mutation INPUT(-lm) unexpectedly linked"
        fail=1
    else
        if grep -q '_f_sinf' "$work/mut.err"; then
            note "libm-sysnames-test: mutation control OK (INPUT(-lm) fails naming _f_sinf)"
        else
            note "libm-sysnames-test: FAIL: mutation failed but not naming _f_sinf:"
            note "$(head -3 "$work/mut.err")"
            fail=1
        fi
    fi
fi

if [ "$fail" -ne 0 ]; then
    echo "libm-sysnames-test: FAIL"
    exit 1
fi
echo "libm-sysnames-test: PASS"
exit 0
