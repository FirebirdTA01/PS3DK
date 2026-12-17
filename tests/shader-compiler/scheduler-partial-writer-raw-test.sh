#!/usr/bin/env bash
# scheduler-partial-write-raw: The FP scheduler must model RAW dependency edges for partial-writemask
# writers to the same register, preventing consumers from being scheduled before
# earlier lane writes.
#
# Measured on test_02_add.fcg: `float3 result = col1 + col2; output.color = float4(result, 1.0);`
# Under the defect, the final ADD was scheduled at instruction 10 while operand
# lane writes were emitted at instructions 14 and 23.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

if [[ -z "$compiler" ]]; then
    compiler="$repo_root/tools/rsx-cg-compiler/build/rsx-cg-compiler"
fi
[[ -x "$compiler" ]] || fail "rsx-cg-compiler not executable: $compiler"

work="${TMPDIR:-/tmp}/ps3dk-scheduler-raw-test.$$"
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT

shaders="$repo_root/tools/rsx-cg-compiler/tests/shaders"
src="$shaders/test_02_add.fcg"
[[ -f "$src" ]] || fail "fixture missing: $src"

# The ucode dump is on stdout and the diagnostics are on stderr; merging
# them lets a stderr line land INSIDE a hex row, which costs the row,
# shifts every later one and decodes a constant as an instruction writing
# a register nothing reads (the false R33, 2026-09-07).  Keep them apart;
# the decoder's refusal is the fallback, not the fix.
log="$work/test_02_add.log"
err="${log%.log}.err"
(
    ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
    timeout "${PS3TC_SHADER_TEST_TIMEOUT:-15s}" "$compiler" \
        -p sce_fp_rsx "$src"
) >"$log" 2>"$err" || {
    tail -n 30 "$err" >&2
    fail "test_02_add.fcg did not compile"
}

python3 - "$repo_root/tests/shader-compiler" "$log" <<'PY'
import sys, os
sys.path.insert(0, sys.argv[1])
from ucode_decode import groups

gs = groups(sys.argv[2])
if not gs:
    sys.exit("FAIL: no ucode groups decoded from log")

# Track all writers for each temp register: reg -> list of (instruction index, lanes)
writers = {}
for i, w in enumerate(gs):
    none = (w[0] >> 30) & 1
    dst = (w[0] >> 1) & 0x3f
    if not none:
        writers.setdefault(dst, []).append((i, (w[0] >> 9) & 0xf))

# Find the vector ADD instruction that computes col1 + col2 into R0.xyz
# Opcode 0x03 (ADD), dst=R0, mask has .xyz bits set (0x7)
add_idx = None
add_srcs = []
for i, w in enumerate(gs):
    opcode = (w[0] >> 24) & 0x3f
    dst = (w[0] >> 1) & 0x3f
    mask = (w[0] >> 9) & 0xf
    if opcode == 0x03 and dst == 0 and (mask & 0x7) != 0:
        add_idx = i
        src0_type = w[1] & 3
        src0_reg = (w[1] >> 2) & 0x3f
        src1_type = w[2] & 3
        src1_reg = (w[2] >> 2) & 0x3f
        if src0_type == 0:  # TEMP
            add_srcs.append((src0_reg, {(w[1] >> (9 + 2 * l)) & 3 for l in range(4) if mask >> l & 1}))
        if src1_type == 0:  # TEMP
            add_srcs.append((src1_reg, {(w[2] >> (9 + 2 * l)) & 3 for l in range(4) if mask >> l & 1}))
        break

if add_idx is None:
    sys.exit("FAIL: could not find final ADD instruction writing to R0.xyz")

if not add_srcs:
    sys.exit("FAIL: final ADD did not read temporary register operands")

# Every lane the ADD reads must be written before it, and not again after it.
# The ADD may write the register it reads: it reads first.
for src_reg, lanes in add_srcs:
    for lane in sorted(lanes):
        at = [i for i, written in writers.get(src_reg, []) if written >> lane & 1 and i != add_idx]
        late = [i for i in at if i > add_idx]
        if late or not at:
            sys.exit(
                f"FAIL: RAW hazard on R{src_reg}.{'xyzw'[lane]}: "
                + (f"writer at instruction {late[0]} was scheduled after" if late else "nothing writes it before")
                + f" the consuming ADD at instruction {add_idx} (scheduler-partial-write-raw regression)"
            )

print(f"scheduler-partial-writer-raw-test: ok (ADD at {add_idx} correctly follows all operand writers {[r for r, _ in add_srcs]})")
PY

printf 'PASS: scheduler-partial-writer-raw-test\n'
