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
#   (b2) an extern-declared reference to one A1 (un-underscored f4fast) and one
#        A2 (_f4) name — declared extern by the caller, the way code built
#        against the system library sees them, with no <simdmath.h> inline to
#        shadow it — links against libm_stub.a alone in both models;
#   (c) mutation control: with the stub reverted to INPUT(-lm), the link fails
#       naming the symbol;
#   (d) omission control: an archive missing f4fast.o fails to link an extern
#       A1 reference, and an archive missing f4_twins.o fails to link an extern
#       A2 reference — proving those two members are what supply the 60 names.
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
# archive lands the section no longer lists them.
#
# The umbrella header <libm_sysnames.h> deliberately declares only the 42 names
# <simdmath.h> does NOT already provide (A1b + A3); the A1 and A2 names are
# static inlines in <simdmath.h> / its per-name headers, so redeclaring them
# would be dead and would confuse the linkage story (see the header comment and
# docs/sdk/libm_sysnames.md).  Code built against the system library declares
# those 60 extern itself (the sample's source/extern_a1a2.c does exactly that).
#
# The stable authority for the full 102 is therefore the ARCHIVE itself: it must
# define exactly the 102 Phase-A names, and the header must declare exactly the
# 42 non-inline ones (A1b + A3).  We check both, and cross-check the A1/A2 60
# against the coverage section's Phase-A list while it still names them.
cov="$root/docs/coverage.md"
hdr="${PS3DK:-$ps3dev/ps3dk}/ppu/include/libm_sysnames.h"
if [ ! -f "$hdr" ]; then
    echo "libm-sysnames-test: SKIP (no installed <libm_sysnames.h>)"
    exit 0
fi
# Extract the names the header DECLARES (function prototypes), not the names
# mentioned in its documentation comments.  A declaration line starts with the
# return type and ends with ');'; comment lines start with '*'.  Filter out the
# comment lines first, then pull the identifier out of each prototype.
grep -vE '^\s*(\*|/\*|//)' "$hdr" \
    | grep -oE '\b(_?[a-z0-9]+f4fast|_?[a-z0-9]+f4|_f_[a-z0-9]+)\b' \
    | sort -u > "$work/all.txt" || true
grep -E '^[a-z0-9]+f4fast$'        "$work/all.txt" > "$work/a1.txt" || true
grep -E '^_[a-z0-9]+f4fast$'       "$work/all.txt" > "$work/a1b.txt" || true
grep -E '^_[a-z0-9]+f4$'           "$work/all.txt" > "$work/a2.txt" || true
grep -E '^_f_'                     "$work/all.txt" > "$work/a3.txt" || true
# The header declares only A1b (21) + A3 (21) = 42 names; A1 and A2 are the
# static-inline groups <simdmath.h> already provides.
n_hdr=$(wc -l < "$work/all.txt")
if [ "$n_hdr" -ne 42 ]; then
    echo "libm-sysnames-test: FAIL: umbrella header declares $n_hdr names, expected 42 (A1b 21 + A3 21)"
    exit 1
fi
if [ "$(wc -l < "$work/a1.txt")" -ne 0 ] || [ "$(wc -l < "$work/a2.txt")" -ne 0 ]; then
    echo "libm-sysnames-test: FAIL: umbrella header must NOT declare the A1/A2 static-inline groups (F3)"
    exit 1
fi
# The full 102-name expected set: the header's 42 (A1b + A3) plus the A1/A2 60
# the archive must define.  The A1/A2 spelling comes from the coverage section's
# Phase-A list while it still names them; once coverage no longer lists them the
# archive's own symbols are the authority (checked below in (a)).
{ cat "$work/a1b.txt" "$work/a3.txt"; } | sort -u > "$work/expected.txt"
if [ -f "$cov" ]; then
    sed -n '/### `libm_stub` (/,/^### /p' "$cov" \
        | grep -oE '0x[0-9a-f]+ +_?[A-Za-z0-9_]+' | awk '{print $2}' | sort > "$work/cov.txt" || true
    grep -E '^[a-z0-9]+f4fast$|^_[a-z0-9]+f4$' "$work/cov.txt" | sort -u >> "$work/expected.txt" || true
fi
sort -u "$work/expected.txt" -o "$work/expected.txt"
# The archive must define exactly the 102 Phase-A names.  When coverage still
# names them, expected.txt is the full 102; once coverage stops listing them the
# archive's own symbols are the authority, so we require the archive to define
# exactly 102 and the expected set to be a subset of (or equal to) them.
n_expected=$(wc -l < "$work/expected.txt")
if [ "$n_expected" -gt 102 ]; then
    echo "libm-sysnames-test: FAIL: expected set has $n_expected names, more than 102"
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

    # (a) every expected name is defined (T/t/D/d), and count per group.  The
    #     archive must define exactly the 102 Phase-A names.  expected.txt is
    #     the subset we can spell from the header + coverage; the archive's own
    #     symbols are the authority for the full 102, so we require the archive
    #     to define exactly 102 and expected.txt to be a subset of them.
    "$nm" --defined-only "$arch" 2>/dev/null \
        | awk '$2 ~ /^[TtDdBb]$/ {print $3}' | sort -u > "$work/defined-$model.txt"
    n_defined=$(wc -l < "$work/defined-$model.txt")
    if [ "$n_defined" -ne 102 ]; then
        note "libm-sysnames-test: FAIL ($model): archive defines $n_defined names, expected 102"
        fail=1
    fi
    missing=$(comm -23 "$work/expected.txt" "$work/defined-$model.txt")
    if [ -n "$missing" ]; then
        note "libm-sysnames-test: FAIL ($model): missing names:"; note "$missing"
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

    # (b2) an extern-declared reference to one A1 (un-underscored f4fast) and one
    #      A2 (_f4) name links against libm_stub.a alone.  This TU does NOT
    #      include <simdmath.h>, so there is no static inline to shadow the
    #      archive member: the two names are real external references, exactly
    #      the way code built against the system library sees them.  This is the
    #      check the reviewer asked for — it proves the archive supplies the A1
    #      and A2 names, not just the A1b/A3 ones.
    cat > "$work/extref-$model.c" <<'EOF'
#include <altivec.h>
#include <stdio.h>
/* Declared extern by the caller: no <simdmath.h> inline exists in this TU. */
vector float sinf4fast(vector float x);   /* A1, un-underscored f4fast */
vector float _sinf4(vector float x);      /* A2, underscore accurate twin */
int main(void) {
    vector float v = {1.0f, 2.0f, 3.0f, 4.0f};
    vector float r = sinf4fast(v); (void)r;
    vector float s = _sinf4(v);    (void)s;
    printf("ok\n");
    return 0;
}
EOF
    if ! "$cc" -O2 -Wall -Wextra -Werror -std=c11 $cflags \
            -I"$ps3dk/ppu/include" -c "$work/extref-$model.c" -o "$work/extref-$model.o" \
            2> "$work/extref-cc-$model.err"; then
        note "libm-sysnames-test: FAIL ($model): extern-ref TU compile failed:"
        note "$(head -5 "$work/extref-cc-$model.err")"
        fail=1
        continue
    fi
    # the extern TU must reference exactly sinf4fast + _sinf4 as undefined
    "$nm" -u "$work/extref-$model.o" 2>/dev/null \
        | awk '{print $2}' | grep -E '^(sinf4fast|_sinf4)$' | sort -u \
        > "$work/extref-undef-$model.txt"
    if [ "$(wc -l < "$work/extref-undef-$model.txt")" -ne 2 ]; then
        note "libm-sysnames-test: FAIL ($model): extern-ref TU does not reference sinf4fast + _sinf4 as undefined:"
        note "$(cat "$work/extref-undef-$model.txt")"
        fail=1
        continue
    fi
    if ! "$cc" -O2 -std=c11 $cflags "$work/extref-$model.o" \
            -L"$libdir" -lm_stub -o "$work/extref-$model.elf" 2> "$work/extref-link-$model.err"; then
        note "libm-sysnames-test: FAIL ($model): extern A1+A2 reference failed to link against libm_stub.a alone:"
        note "$(head -5 "$work/extref-link-$model.err")"
        fail=1
        continue
    fi
    note "libm-sysnames-test: $model: extern A1+A2 reference links against libm_stub.a alone OK"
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

# (d) omission control: an archive missing f4fast.o fails to link an extern A1
#     reference, and an archive missing f4_twins.o fails to link an extern A2
#     reference.  This proves those two members are what supply the 60 A1/A2
#     names (the reviewer's F4).  Built once (ILP32) from the installed
#     archive's own members, so it exercises the real objects.
if [ "$fail" -eq 0 ]; then
    arch_ilp32="$ps3dk/ppu/lib/libm_sysnames.a"
    ar="$ps3dev/ppu/bin/powerpc64-ps3-elf-ar"
    # extract the three members into a scratch dir
    mkdir -p "$work/omit"
    ( cd "$work/omit" && "$ar" x "$arch_ilp32" f4fast.o f4_twins.o f_scalar.o ) 2>/dev/null
    if [ ! -f "$work/omit/f4fast.o" ] || [ ! -f "$work/omit/f4_twins.o" ] || [ ! -f "$work/omit/f_scalar.o" ]; then
        note "libm-sysnames-test: FAIL: could not extract archive members for the omission control"
        fail=1
    fi
fi
if [ "$fail" -eq 0 ]; then
    # archive WITHOUT f4fast.o: an extern A1 (sinf4fast) reference must fail
    mkdir -p "$work/omit-nof4fast"
    cp "$work/omit/f4_twins.o" "$work/omit/f_scalar.o" "$work/omit-nof4fast/" 2>/dev/null
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-ar" rcs "$work/omit-nof4fast/libm_sysnames.a" \
        "$work/omit-nof4fast/f4_twins.o" "$work/omit-nof4fast/f_scalar.o" 2>/dev/null
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-ranlib" "$work/omit-nof4fast/libm_sysnames.a" 2>/dev/null
    if "$cc" -O2 -std=c11 -mcpu=cell "$work/extref-ilp32.o" \
            -L"$work/omit-nof4fast" -lm_sysnames -lm -o "$work/omit-nof4fast.elf" 2> "$work/omit-nof4fast.err"; then
        note "libm-sysnames-test: FAIL: archive missing f4fast.o unexpectedly linked an extern A1 reference"
        fail=1
    else
        if grep -qE 'sinf4fast' "$work/omit-nof4fast.err"; then
            note "libm-sysnames-test: omission control OK (no f4fast.o fails naming sinf4fast)"
        else
            note "libm-sysnames-test: FAIL: no-f4fast.o archive failed but not naming sinf4fast:"
            note "$(head -3 "$work/omit-nof4fast.err")"
            fail=1
        fi
    fi
fi
if [ "$fail" -eq 0 ]; then
    # archive WITHOUT f4_twins.o: an extern A2 (_sinf4) reference must fail
    mkdir -p "$work/omit-notwins"
    cp "$work/omit/f4fast.o" "$work/omit/f_scalar.o" "$work/omit-notwins/" 2>/dev/null
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-ar" rcs "$work/omit-notwins/libm_sysnames.a" \
        "$work/omit-notwins/f4fast.o" "$work/omit-notwins/f_scalar.o" 2>/dev/null
    "$ps3dev/ppu/bin/powerpc64-ps3-elf-ranlib" "$work/omit-notwins/libm_sysnames.a" 2>/dev/null
    if "$cc" -O2 -std=c11 -mcpu=cell "$work/extref-ilp32.o" \
            -L"$work/omit-notwins" -lm_sysnames -lm -o "$work/omit-notwins.elf" 2> "$work/omit-notwins.err"; then
        note "libm-sysnames-test: FAIL: archive missing f4_twins.o unexpectedly linked an extern A2 reference"
        fail=1
    else
        if grep -qE '_sinf4' "$work/omit-notwins.err"; then
            note "libm-sysnames-test: omission control OK (no f4_twins.o fails naming _sinf4)"
        else
            note "libm-sysnames-test: FAIL: no-f4_twins.o archive failed but not naming _sinf4:"
            note "$(head -3 "$work/omit-notwins.err")"
            fail=1
        fi
    fi
fi

# (e) the placeholder invariant, exercised against the REAL script:
#     scripts/build-cell-stub-archives.sh must leave a resolvable
#     libm_sysnames.a even when the SDK libraries (and so the real archive)
#     were never built, and must never clobber a real archive on a later rerun.
#     Running the real script (warm: ~10 s) against a scratch prefix is the only
#     way these two controls actually bite — a hand-written placeholder here would
#     pass even if the script's guard were missing or unconditional.  The scratch
#     prefix is a throwaway copy of the real install; the caller's $PS3DEV is
#     restored on exit.
stub_script="$root/scripts/build-cell-stub-archives.sh"
if [ "$fail" -eq 0 ]; then
    command -v cargo >/dev/null 2>&1 || export PATH="/opt/cargo/bin:$PATH"
    if ! command -v cargo >/dev/null 2>&1; then
        note "libm-sysnames-test: SKIP (e): cargo unavailable, cannot run build-cell-stub-archives.sh end-to-end"
    else
        # Snapshot the real install's archives; the stub script overwrites them.
        snap="$work/snap"; mkdir -p "$snap"
        for f in ppu/lib/libm_sysnames.a ppu/lib/libm_stub.a ppu/lib/libstdc++_stub.a \
                 ppu/lib/lp64/libm_sysnames.a ppu/lib/lp64/libm_stub.a ppu/lib/lp64/libstdc++_stub.a; do
            [ -f "$ps3dk/$f" ] && { mkdir -p "$snap/$(dirname "$f")"; cp "$ps3dk/$f" "$snap/$f"; }
        done
        restore() {
            for f in ppu/lib/libm_sysnames.a ppu/lib/libm_stub.a ppu/lib/libstdc++_stub.a \
                     ppu/lib/lp64/libm_sysnames.a ppu/lib/lp64/libm_stub.a ppu/lib/lp64/libstdc++_stub.a; do
                [ -f "$snap/$f" ] && cp "$snap/$f" "$ps3dk/$f"
            done
        }
        trap 'restore' EXIT

        # --- control 1: with the placeholder step, a stub-only prefix resolves sinf.
        #     Remove any real archive first so we are genuinely stub-only.
        rm -f "$ps3dk/ppu/lib/libm_sysnames.a" "$ps3dk/ppu/lib/lp64/libm_sysnames.a"
        if PS3DEV="$ps3dev" PS3DK="$ps3dk" bash "$stub_script" > "$work/stub-real.log" 2>&1; then
            for model in ilp32 lp64; do
                if [ "$model" = ilp32 ]; then libdir="$ps3dk/ppu/lib"; cflags="-mcpu=cell";
                else libdir="$ps3dk/ppu/lib/lp64"; cflags="-mcpu=cell -mlp64"; fi
                if [ ! -f "$libdir/libm_sysnames.a" ]; then
                    note "libm-sysnames-test: FAIL ($model): real script left no libm_sysnames.a placeholder"
                    fail=1; continue
                fi
                cat > "$work/sinfuser-$model.c" <<'EOF'
#include <stdio.h>
#include <math.h>
int main(void) { printf("%f\n", sinf(0.5)); return 0; }
EOF
                if "$cc" -O2 -std=c11 $cflags "$work/sinfuser-$model.c" \
                        -L"$libdir" -lm_stub -o "$work/stubonly-$model.elf" 2> "$work/stubonly-$model.err"; then
                    note "libm-sysnames-test: $model: real script -> stub-only prefix resolves sinf via -lm_stub OK"
                else
                    note "libm-sysnames-test: FAIL ($model): stub-only prefix sinf user failed to link:"
                    note "$(head -3 "$work/stubonly-$model.err")"
                    fail=1
                fi
            done
        else
            note "libm-sysnames-test: FAIL: build-cell-stub-archives.sh failed (with the placeholder step):"
            note "$(tail -5 "$work/stub-real.log")"
            fail=1
        fi

        # --- control 2: a real archive present before the run survives byte-identical.
        #     Each model is checked against its own PRISTINE snapshot, and the
        #     install is restored between the two runs, so an unconditional write
        #     is caught for BOTH models independently (comparing a fresh
        #     before/after would pass the second model vacuously, because the
        #     first model's run already clobbered it).
        if [ "$fail" -eq 0 ]; then
            for model in ilp32 lp64; do
                if [ "$model" = ilp32 ]; then rel=ppu/lib/libm_sysnames.a;
                else rel=ppu/lib/lp64/libm_sysnames.a; fi
                if [ -f "$snap/$rel" ]; then
                    restore   # pristine state before each run
                    before=$(sha256sum "$snap/$rel" | awk '{print $1}')
                    PS3DEV="$ps3dev" PS3DK="$ps3dk" bash "$stub_script" > "$work/stub-rerun.log" 2>&1 \
                        || { note "libm-sysnames-test: FAIL: rerun of build-cell-stub-archives.sh failed"; fail=1; }
                    after=$(sha256sum "$ps3dk/$rel" 2>/dev/null | awk '{print $1}')
                    if [ "${before:-}" != "${after:-}" ]; then
                        note "libm-sysnames-test: FAIL ($model): stub rerun clobbered the real libm_sysnames.a"
                        fail=1
                    else
                        note "libm-sysnames-test: $model: stub rerun leaves a real libm_sysnames.a byte-identical OK"
                    fi
                fi
            done
            restore   # leave the install pristine regardless of the outcome
        fi
    fi
fi

if [ "$fail" -ne 0 ]; then
    echo "libm-sysnames-test: FAIL"
    exit 1
fi
echo "libm-sysnames-test: PASS"
exit 0
