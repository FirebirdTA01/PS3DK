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

def hazards(gs, add_idx):
    """Writers of a lane the ADD reads that come after the ADD.  The ADD may write
    the register it reads (R0 = R0 + R1), and a later instruction may write a lane
    of that register the ADD does not read; neither is a write the ADD missed."""
    add = gs[add_idx]
    mask = (add[0] >> 9) & 0xf
    found = []
    for slot in (1, 2):
        if add[slot] & 3:
            continue                                   # not a temporary
        reg = (add[slot] >> 2) & 0x3f
        half = (add[slot] >> 8) & 1
        read = {(add[slot] >> (9 + 2 * k)) & 3 for k in range(4) if mask & (1 << k)}
        for i in range(add_idx + 1, len(gs)):
            w = gs[i]
            if (w[0] >> 30) & 1 or ((w[0] >> 1) & 0x3f) != reg or ((w[0] >> 7) & 1) != half:
                continue
            if read & {k for k in range(4) if (w[0] >> (9 + k)) & 1}:
                found.append((reg, i))
    return found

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
            add_srcs.append(src0_reg)
        if src1_type == 0:  # TEMP
            add_srcs.append(src1_reg)
        break

if add_idx is None:
    sys.exit("FAIL: could not find final ADD instruction writing to R0.xyz")

if not add_srcs:
    sys.exit("FAIL: final ADD did not read temporary register operands")

# No lane the ADD reads is written after the ADD.
for src_reg, w_idx in hazards(gs, add_idx):
    sys.exit(
        f"FAIL: RAW hazard on R{src_reg}: writer at instruction {w_idx} "
        f"was scheduled after the consuming ADD at instruction {add_idx} "
        f"(scheduler-partial-write-raw regression)"
    )

# Control: the same program with the ADD moved to the front has every writer of
# its operand lanes behind it, and the check must say so.
early = [gs[add_idx]] + gs[:add_idx] + gs[add_idx + 1:]
if not hazards(early, 0):
    sys.exit("FAIL: control: an ADD moved ahead of its operand writers was not reported")

print(f"scheduler-partial-writer-raw-test: ok (ADD at {add_idx} correctly follows all operand writers {add_srcs})")
PY

printf 'PASS: scheduler-partial-writer-raw-test\n'
