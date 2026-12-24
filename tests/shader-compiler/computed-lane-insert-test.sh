#!/usr/bin/env bash
# computed-lane-insert: Non-contiguous lane-preserving insert of a computed vector must compile
# on the general path and write all four destination channels into R0 (.yw preserved,
# .xz inserted from computed temp).
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

if [[ -z "$compiler" ]]; then
    compiler="$repo_root/tools/rsx-cg-compiler/build/rsx-cg-compiler"
fi
[[ -x "$compiler" ]] || fail "rsx-cg-compiler not executable: $compiler"

work="${TMPDIR:-/tmp}/ps3dk-computed-lane-insert-test.$$"
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT

shaders="$repo_root/tools/rsx-cg-compiler/tests/shaders"
src="$shaders/fp_computed_lane_insert_f.cg"
[[ -f "$src" ]] || fail "fixture missing: $src"

# 1. Shipping path (general lowering)
# The ucode dump is on stdout and the diagnostics are on stderr; merging
# them lets a stderr line land INSIDE a hex row, which costs the row,
# shifts every later one and decodes a constant as an instruction writing
# a register nothing reads (the false R33, 2026-09-07).  Keep them apart;
# the decoder's refusal is the fallback, not the fix.
log_gen="$work/computed_lane_insert_general.log"
err_gen="$work/computed_lane_insert_general.err"
(
    ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
    timeout "${PS3TC_SHADER_TEST_TIMEOUT:-15s}" "$compiler" \
        -p sce_fp_rsx "$src"
) >"$log_gen" 2>"$err_gen" || {
    tail -n 30 "$err_gen" >&2
    fail "fp_computed_lane_insert_f.cg did not compile on shipping path"
}

python3 - "$repo_root/tests/shader-compiler" "$log_gen" <<'PY'
import sys
sys.path.insert(0, sys.argv[1])
from ucode_decode import groups

gs = groups(sys.argv[2])
if not gs:
    sys.exit("FAIL: no ucode groups decoded from general path log")

# Accumulate all write masks written to R0 (dst == 0, none == 0)
combined_mask = 0
has_x_insert = False
has_z_insert = False

for i, w in enumerate(gs):
    none = (w[0] >> 30) & 1
    dst = (w[0] >> 1) & 0x3f
    mask = (w[0] >> 9) & 0xf
    if not none and dst == 0:
        combined_mask |= mask
        if mask & 0x1:
            has_x_insert = True
        if mask & 0x4:
            has_z_insert = True

if combined_mask != 0xF:
    sys.exit(
        f"FAIL: R0 channels not fully written: combined mask 0x{combined_mask:X} != 0xF "
        f"(expected all 4 channels .xyzw; computed-lane-insert regression)"
    )

if not has_x_insert or not has_z_insert:
    sys.exit("FAIL: non-contiguous lane inserts for .x (bit 0) and .z (bit 2) not present in ucode")

print(f"computed-lane-insert-test: ok (general path writes all channels 0x{combined_mask:X} with non-contiguous .x/.z inserts)")
PY

# legacy-path control removed with the shape matcher (chore/rsxcg-remove-legacy-lowering); it proved the fixture is a non-literal VecInsert the matcher refused (literal-lane-insert).

# PREDICATION, read from the CONTAINER FIELDS, not from the decoded text: a
# container whose colour write carried NVFX_COND_FL - a write that never
# executes - decodes to the same text as an unconditional one, and every
# row above would still pass on it.  predication_check.py reads the
# condition test (hw[1] bits 18..20), the condition-code write (hw[0] bit 8)
# and the OUT_NONE shape off the container; its --control contract flips the
# first R0 write to NVFX_COND_FL and requires the same predicate to reject
# it BY REASON, so a rejection for an unrelated field does not satisfy it.
emit_container() {  # <src> <out>
    (
        ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
        timeout "${PS3TC_SHADER_TEST_TIMEOUT:-15s}" "$compiler" \
            -p sce_fp_rsx --emit-container "$2" "$1"
    ) >"$work/container.log" 2>"$work/container.err"
}
predication="$repo_root/tests/shader-compiler/predication_check.py"
[[ -f "$predication" ]] || fail "predication_check.py is missing"
emit_container "$src" "$work/computed_lane_insert.fpo" || {
    tail -n 20 "$work/container.err" >&2
    fail "the container build failed - predication cannot be read"
}
# The guard's own diagnostic ends the output: predication_check's FAIL line
# carries the reason, and this driver does not print a generic line after it.
python3 "$predication" "$work/computed_lane_insert.fpo"
python3 "$predication" "$work/computed_lane_insert.fpo" --control ||
    fail "the COND_FL control was NOT rejected - the predication predicate is too weak to see a write that never executes"

# VALUE.  The masks above only say that something wrote every channel: when
# the second insert is lost, the copy of the varying covers .z as well.  So
# the program is evaluated, with inputs that differ in every lane.  After the
# predication check, so that a write that never executes is reported as that.
python3 - "$repo_root/tests/shader-compiler" "$work/computed_lane_insert.fpo" <<'PY'
import sys
sys.path.insert(0, sys.argv[1])
import fp_eval

with open(sys.argv[2], "rb") as f:
    blob = f.read()
for color, fog in (
    ([0.125, 0.25, 0.375, 0.5], [1.25, 1.5, 1.75, 2.0]),
    ([3.0, -4.0, 5.0, -6.0], [-0.5, 7.0, 0.75, 9.0]),
):
    want = [fog[0] * 0.5, color[1], fog[2] * 0.5, color[3]]
    try:
        got = fp_eval.evaluate(blob, {"COL0": color, "TEX0": fog})
    except fp_eval.Unmodelled as e:
        sys.exit(f"FAIL: the program could not be evaluated: {e}")
    if got != want:
        sys.exit(f"FAIL: color {color} fog {fog}: got {got}, expected {want}")
print("computed-lane-insert-test: ok (values: .xz computed, .yw from the varying)")
PY

printf 'PASS: computed-lane-insert-test\n'
