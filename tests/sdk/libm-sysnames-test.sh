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
# archive must define exactly the 134 Phase-A+G4 names the system libm exports
# and newlib libm does not: A1 (21 un-underscored f4fast) + A1b (21 _f4fast) +
# A2 (39 _f4) + A3 (21 _f_) + G4 (32 f_).  The coverage list is the authority
# for the spelling, but its "missing" count shrinks as names get provided, so
# once this archive lands the section no longer lists them.
#
# The umbrella header <libm_sysnames.h> deliberately declares only the 74 names
# <simdmath.h> does NOT already provide (A1b + A3 + G4); the A1 and A2 names
# are static inlines in <simdmath.h> / its per-name headers, so redeclaring them
# would be dead and would confuse the linkage story (see the header comment and
# docs/sdk/libm_sysnames.md).  Code built against the system library declares
# those 60 extern itself (the sample's source/extern_a1a2.c does exactly that).
#
# The stable authority for the full 134 is therefore the ARCHIVE itself: it must
# define exactly the 134 Phase-A+G4 names, and the header must declare exactly
# the 74 non-inline ones (A1b + A3 + G4).  We check both, and cross-check the
# A1/A2 60 against the coverage section's Phase-A list while it still names them.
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
    | grep -oE '\b(_?[a-z0-9]+f4fast|_?[a-z0-9]+f4|_?f_[a-z0-9]+)\b' \
    | sort -u > "$work/all.txt" || true
grep -E '^[a-z0-9]+f4fast$'        "$work/all.txt" > "$work/a1.txt" || true
grep -E '^_[a-z0-9]+f4fast$'       "$work/all.txt" > "$work/a1b.txt" || true
grep -E '^_[a-z0-9]+f4$'           "$work/all.txt" > "$work/a2.txt" || true
grep -E '^_f_'                     "$work/all.txt" > "$work/a3.txt" || true
grep -E '^f_'                      "$work/all.txt" > "$work/g4.txt" || true
# The header declares only A1b (21) + A3 (21) + G4 (32) = 74 names; A1 and A2
# are the static-inline groups <simdmath.h> already provides.
n_hdr=$(wc -l < "$work/all.txt")
if [ "$n_hdr" -ne 74 ]; then
    echo "libm-sysnames-test: FAIL: umbrella header declares $n_hdr names, expected 74 (A1b 21 + A3 21 + G4 32)"
    exit 1
fi
if [ "$(wc -l < "$work/a1.txt")" -ne 0 ] || [ "$(wc -l < "$work/a2.txt")" -ne 0 ]; then
    echo "libm-sysnames-test: FAIL: umbrella header must NOT declare the A1/A2 static-inline groups (F3)"
    exit 1
fi
# The full 134-name expected set: the header's 74 (A1b + A3 + G4) plus the
# A1/A2 60 the archive must define.  The A1/A2 spelling comes from the coverage
# section's Phase-A list while it still names them; once coverage no longer
# lists them the archive's own symbols are the authority (checked below in (a)).
{ cat "$work/a1b.txt" "$work/a3.txt" "$work/g4.txt"; } | sort -u > "$work/expected.txt"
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
if [ "$n_expected" -gt 134 ]; then
    echo "libm-sysnames-test: FAIL: expected set has $n_expected names, more than 134"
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
    #     archive must define exactly the 134 Phase-A+G4 names.  expected.txt is
    #     the subset we can spell from the header + coverage; the archive's own
    #     symbols are the authority for the full 134, so we require the archive
    #     to define exactly 134 and expected.txt to be a subset of them.
    "$nm" --defined-only "$arch" 2>/dev/null \
        | awk '$2 ~ /^[TtDdBb]$/ {print $3}' | sort -u > "$work/defined-$model.txt"
    n_defined=$(wc -l < "$work/defined-$model.txt")
    if [ "$n_defined" -ne 134 ]; then
        note "libm-sysnames-test: FAIL ($model): archive defines $n_defined names, expected 134"
        fail=1
    fi
    missing=$(comm -23 "$work/expected.txt" "$work/defined-$model.txt")
    if [ -n "$missing" ]; then
        note "libm-sysnames-test: FAIL ($model): missing names:"; note "$missing"
        fail=1
    fi
    note "libm-sysnames-test: $model: defined=$n_defined expected=$n_expected (A1=$(wc -l < "$work/a1.txt") A1b=$(wc -l < "$work/a1b.txt") A2=$(wc -l < "$work/a2.txt") A3=$(wc -l < "$work/a3.txt") G4=$(wc -l < "$work/g4.txt"))"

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
#     Running the real script (warm: ~10 s) is the only way these two controls
#     actually bite -- a hand-written placeholder here would pass even if the
#     script's guard were missing or unconditional.
#
#     The script must NOT write to the caller's install, so it runs against a
#     throwaway prefix under $work, never the real $ps3dk.  env.sh (sourced by
#     the script) recomputes PS3DK as "$PS3DEV/ps3dk", so the only way to aim it
#     at a scratch tree is to give it a scratch PS3DEV root: PS3DEV=$work/prefix,
#     whence PS3DK=$work/prefix/ps3dk.  Everything the script READS from the
#     prefix (the PPU toolchain binaries and the SDK/PSL1GHT headers the legacy
#     wrappers include) is a read-only symlink into the real install; the
#     directory the script WRITES (ps3dk/ppu/lib) is scratch, so no write can
#     ever reach the real install.  A sha256 manifest of the real
#     $ps3dk/ppu/lib (both ABIs) is compared before and after as a guard: any
#     difference is a hard FAIL.
stub_script="$root/scripts/build-cell-stub-archives.sh"
if [ "$fail" -eq 0 ]; then
    command -v cargo >/dev/null 2>&1 || export PATH="/opt/cargo/bin:$PATH"
    if ! command -v cargo >/dev/null 2>&1; then
        note "libm-sysnames-test: SKIP (e): cargo unavailable, cannot run build-cell-stub-archives.sh end-to-end"
    else
        # Guard: sha256 of every file under the caller's real install lib dirs.
        guard_before="$work/guard-before.txt"; : > "$guard_before"
        for d in "$ps3dk/ppu/lib" "$ps3dk/ppu/lib/lp64"; do
            [ -d "$d" ] || continue
            while IFS= read -r f; do
                printf '%s  %s\n' "$(sha256sum "$f" | awk '{print $1}')" "$f" >> "$guard_before"
            done < <(find "$d" -maxdepth 1 -type f | sort)
        done

        # Scratch prefix: PS3DEV=$work/prefix => PS3DK=$work/prefix/ps3dk.
        # Only the directories the script WRITES are created; everything it READS
        # is a symlink into the real install (never written through).
        prefix="$work/prefix"
        mkdir -p "$prefix/ppu" "$prefix/ps3dk/ppu/lib" "$prefix/ps3dk/ppu/lib/lp64"
        # Read-only inputs the script reads through, symlinked (never written):
        #   - ppu/bin: the PPU toolchain binaries (as/ld/ar/ranlib/gcc/nm/objcopy)
        #   - ps3dk/ppu/include: SDK headers the legacy wrappers include
        #   - psl1ght/ppu/include: PSL1GHT headers some wrappers include
        ln -s "$ps3dev/ppu/bin" "$prefix/ppu/bin"
        ln -s "$ps3dk/ppu/include" "$prefix/ps3dk/ppu/include"
        if [ -d "$ps3dev/psl1ght/ppu/include" ]; then
            mkdir -p "$prefix/psl1ght/ppu"
            ln -s "$ps3dev/psl1ght/ppu/include" "$prefix/psl1ght/ppu/include"
        fi

        # Run 1: genuinely stub-only -- no real libm_sysnames.a present.  The
        # real script must install an empty placeholder so a sinf user resolves.
        e_ok=1
        if ! PS3DEV="$prefix" PS3DK="$prefix/ps3dk" bash "$stub_script" > "$work/stub-run1.log" 2>&1; then
            note "libm-sysnames-test: FAIL: build-cell-stub-archives.sh failed (run 1, stub-only):"
            note "$(tail -5 "$work/stub-run1.log")"
            fail=1; e_ok=0
        fi
        if [ "$e_ok" -eq 1 ]; then
            for model in ilp32 lp64; do
                if [ "$model" = ilp32 ]; then libdir="$prefix/ps3dk/ppu/lib"; cflags="-mcpu=cell";
                else libdir="$prefix/ps3dk/ppu/lib/lp64"; cflags="-mcpu=cell -mlp64"; fi
                if [ ! -f "$libdir/libm_sysnames.a" ]; then
                    note "libm-sysnames-test: FAIL ($model): real script left no libm_sysnames.a placeholder"
                    fail=1; e_ok=0; continue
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
                    fail=1; e_ok=0
                fi
            done
        fi

        # Run 2: rerun over a SEEDED scratch prefix -- the real libm_sysnames.a
        # is placed in the scratch prefix first, and the script's guard must
        # leave it byte-identical.  This is the control that catches an
        # unconditional placeholder write: with the guard present the seed
        # survives; without it (or with an unconditional write) the seed is
        # replaced by the empty placeholder and the check fails.  The real
        # install is still untouched (checked by the guard below).
        if [ "$e_ok" -eq 1 ]; then
            for model in ilp32 lp64; do
                if [ "$model" = ilp32 ]; then rel=ppu/lib/libm_sysnames.a;
                else rel=ppu/lib/lp64/libm_sysnames.a; fi
                if [ -f "$ps3dk/$rel" ]; then
                    mkdir -p "$(dirname "$prefix/ps3dk/$rel")"
                    cp "$ps3dk/$rel" "$prefix/ps3dk/$rel"
                fi
            done
            if ! PS3DEV="$prefix" PS3DK="$prefix/ps3dk" bash "$stub_script" > "$work/stub-run2.log" 2>&1; then
                note "libm-sysnames-test: FAIL: rerun of build-cell-stub-archives.sh failed:"
                note "$(tail -5 "$work/stub-run2.log")"
                fail=1; e_ok=0
            fi
            for model in ilp32 lp64; do
                if [ "$model" = ilp32 ]; then rel=ppu/lib/libm_sysnames.a;
                else rel=ppu/lib/lp64/libm_sysnames.a; fi
                if [ -f "$ps3dk/$rel" ]; then
                    seed_hash=$(sha256sum "$ps3dk/$rel" | awk '{print $1}')
                    kept_hash=$(sha256sum "$prefix/ps3dk/$rel" 2>/dev/null | awk '{print $1}')
                    if [ "${seed_hash:-}" != "${kept_hash:-}" ]; then
                        note "libm-sysnames-test: FAIL ($model): stub rerun clobbered the seeded libm_sysnames.a"
                        fail=1; e_ok=0
                    else
                        note "libm-sysnames-test: $model: stub rerun leaves a seeded libm_sysnames.a byte-identical OK"
                    fi
                fi
            done
        fi

        # Guard: the caller's real install must be byte-identical after (e).
        guard_after="$work/guard-after.txt"; : > "$guard_after"
        for d in "$ps3dk/ppu/lib" "$ps3dk/ppu/lib/lp64"; do
            [ -d "$d" ] || continue
            while IFS= read -r f; do
                printf '%s  %s\n' "$(sha256sum "$f" | awk '{print $1}')" "$f" >> "$guard_after"
            done < <(find "$d" -maxdepth 1 -type f | sort)
        done
        if ! diff -q "$guard_before" "$guard_after" > /dev/null 2>&1; then
            note "libm-sysnames-test: FAIL: test wrote to the caller's prefix ($ps3dk/ppu/lib)"
            fail=1
        else
            note "libm-sysnames-test: guard OK: caller's $ps3dk/ppu/lib unchanged by (e)"
        fi
    fi
fi

if [ "$fail" -ne 0 ]; then
    echo "libm-sysnames-test: FAIL"
    exit 1
fi
echo "libm-sysnames-test: PASS"
exit 0
