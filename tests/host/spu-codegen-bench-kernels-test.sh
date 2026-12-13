#!/usr/bin/env bash
# hello-spu-codegen-bench: the checksums the PPU side expects for the integer
# kernels must be the ones the kernels produce.  Builds the kernel source on
# the host at -O0 and -O2, runs every kernel twice, and compares each
# integer checksum with the constant in source/main.c.  The float kernels
# (expected 0 in main.c) are not compared: SPU single precision rounds
# toward zero, so host and SPU results may differ.
set -u
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
sample="$repo_root/samples/spu/hello-spu-codegen-bench"
cc="${CC:-cc}"
work="$(mktemp -d)"
trap 'rm -f "$work"/*; rmdir "$work"' EXIT
fail=0
ok()  { printf 'spu-codegen-bench-kernels: ok   %s\n' "$*"; }
bad() { printf 'spu-codegen-bench-kernels: FAIL %s\n' "$*"; fail=1; }

cat > "$work/driver.c" <<'EOF'
#include <stdio.h>
#include "kernels.h"
int main(void)
{
    for (int k = 0; k < BENCH_KERNELS; k++) {
        bench_setup(k);
        unsigned a = bench_run(k);
        bench_setup(k);
        unsigned b = bench_run(k);
        printf("%d 0x%08x %s\n", k, a, a == b ? "stable" : "unstable");
    }
    return 0;
}
EOF

# Expected values, in row order, from the initializer in source/main.c.
expected=$(awk '/^static const uint32_t expected\[BENCH_KERNELS\] = \{/{on=1; next}
                on && /^\};/{exit}
                on {sub(/,.*/, ""); gsub(/[ u]/, ""); print}' "$sample/source/main.c") \
    || { bad "reading expected[] from main.c failed"; exit 1; }
count=$(printf '%s\n' "$expected" | grep -c .)
[[ "$count" == 11 ]] || { bad "main.c expected[] has $count entries, want 11"; exit 1; }
integer_rows=$(printf '%s\n' "$expected" | grep -vcx '0')
[[ "$integer_rows" == 8 ]] || { bad "main.c pins $integer_rows integer kernels, want 8"; exit 1; }

for opt in -O0 -O2; do
    if ! "$cc" -std=c11 "$opt" -Wall -Wextra -Werror -ffp-contract=off \
            -I"$sample/source" -I"$sample/spu/source" \
            "$sample/spu/source/kernels.c" "$work/driver.c" -o "$work/k$opt"; then
        bad "host build $opt failed"; continue
    fi
    if ! "$work/k$opt" > "$work/out$opt"; then
        bad "host run $opt failed"; continue
    fi
    row=0
    while read -r want; do
        line=$(sed -n "$((row + 1))p" "$work/out$opt")
        read -r idx got stable <<<"$line"
        if [[ "$idx" != "$row" || "$stable" != stable ]]; then
            bad "$opt kernel $row: '$line'"
        elif [[ "$want" == 0 ]]; then
            ok "$opt kernel $row float, not pinned ($got)"
        elif [[ "${got,,}" == "${want,,}" ]]; then
            ok "$opt kernel $row $got"
        else
            bad "$opt kernel $row got $got, main.c expects $want"
        fi
        row=$((row + 1))
    done <<<"$expected"
done

# bulk_copy must observe its whole workload: a kernel that skips the copy,
# skips the clear, or writes only some words must change the checksum.
bulk_want=$(printf '%s\n' "$expected" | sed -n 11p)
mutant() { # <label> <python replace: old> <new>
    python3 - "$sample/spu/source/kernels.c" "$work/mut.c" "$2" "$3" <<'PY' || { bad "$1: mutation not applied"; return; }
import sys
src, dst, old, new = sys.argv[1:5]
s = open(src, encoding='utf-8').read()
if s.count(old) != 1:
    sys.exit(1)
open(dst, 'w', encoding='utf-8').write(s.replace(old, new))
PY
    if ! "$cc" -std=c11 -O2 -w -ffp-contract=off -I"$sample/source" -I"$sample/spu/source" \
            "$work/mut.c" "$work/driver.c" -o "$work/kmut"; then
        bad "$1: build failed"; return
    fi
    local got
    got=$("$work/kmut" | sed -n 11p | awk '{print $2}') || { bad "$1: run failed"; return; }
    [[ -n "$got" && "${got,,}" != "${bulk_want,,}" ]] && ok "$1: checksum changed ($got)" || bad "$1: checksum unchanged ($got)"
}
mutant "bulk_copy without the clear loop" \
    '        for (uint32_t i = n; i < BC_WORDS; i++)
            bc_dst[i] = 0;
' ''
mutant "bulk_copy without the copy loop" \
    '        for (uint32_t i = 0; i < n; i++)
            bc_dst[i] = bc_src[i];
' ''
mutant "bulk_copy clearing one word short" \
    'for (uint32_t i = n; i < BC_WORDS; i++)' 'for (uint32_t i = n; i < BC_WORDS - 1; i++)'
mutant "bulk_copy copying one word short" \
    'for (uint32_t i = 0; i < n; i++)' 'for (uint32_t i = 1; i < n; i++)'

mutant "bulk_copy writing only three words" \
    '        for (uint32_t i = 0; i < n; i++)
            bc_dst[i] = bc_src[i];
        for (uint32_t i = n; i < BC_WORDS; i++)
            bc_dst[i] = 0;
' '        bc_dst[rep] = bc_src[rep];
        bc_dst[n - 1] = bc_src[n - 1];
        bc_dst[BC_WORDS - 1] = 0;
'
[[ $fail == 0 ]] && echo "PASS: spu-codegen-bench-kernels-test" || echo "FAIL: spu-codegen-bench-kernels-test"
exit $fail
