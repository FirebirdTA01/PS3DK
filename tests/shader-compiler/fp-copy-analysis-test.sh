#!/usr/bin/env bash
# The compiler checks each idle step against a fresh analysis. Count only
# analyses used to compile the program, excluding the checks themselves.
set -euo pipefail
compiler="${1:?usage: $0 <rsx-cg-compiler>}"
root="$(cd "$(dirname "$0")/../.." && pwd -P)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
unset RSX_FP_COPIES
export RSX_FP_CHECK_COPIES=1

check_analyses() {
    local source="$1" expected="$2" actual
    if ! "$compiler" -p sce_fp_rsx --emit-container "$work/out" "$root/$source" >"$work/log" 2>&1; then
        cat "$work/log" >&2
        exit 1
    fi
    actual=$(awk '/^Copy analyses: [0-9]+$/ { total += $3 } END { print total+0 }' "$work/log")
    if [[ "$actual" != "$expected" ]]; then
        echo "FAIL: $source needed $actual analyses, expected $expected" >&2
        exit 1
    fi
    echo "PASS: $source used $actual analyses"
}

# Eight failed drops must invalidate the analysis, even after rollback.
check_analyses samples/gcm/hello-ppu-fp-register-bench/shaders/fp_alu_b1.fcg 16
# Both have four folds without removals. Idle steps leave the program alone.
check_analyses tools/rsx-cg-compiler/tests/shaders/fp_scalar_unit_swizzle_f.cg 16
check_analyses tools/rsx-cg-compiler/tests/shaders/fp_asin_acos_lanes_f.cg 20
