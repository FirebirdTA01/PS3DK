#!/usr/bin/env bash
# The container's registerCount must be the highest R slot the ucode
# actually writes, plus one (fragment-output-liveness).
#
# registerCount is a HARDWARE ALLOCATION: the RSX is told how many temp
# registers to reserve for the program.  Nothing in the pipeline checks it
# against the code, and RPCS3 does not enforce it, so BOTH errors are
# invisible to the pixel rig:
#
#   declared too LOW   the program writes a register it was not given.  On
#                      the emulator it reads identical; on the console it
#                      paints garbage.
#   declared too HIGH  the program is refused by the fragment budget for
#                      registers it never touches.  That is the defect this
#                      test exists for: the fragment allocator used to
#                      number its bank from the count of virtual
#                      DEFINITIONS, so a program that held 18 values at a
#                      time declared 62 and was refused at 48.
#
# So the check is an EQUALITY, not a bound, and it is read from the emitted
# BYTES on both sides - the ucode words for the slots, the container header
# for the count - rather than from a diagnostic or a disassembler.
#
# The floor of 2 is the established compiler's minimum (nv40_emit.h); a
# program that writes nothing above R1 still declares 2.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
run_checker() {
    local rc=0
    python3 "$@" || rc=$?
    [[ "$rc" -ne 126 && "$rc" -ne 127 ]] || fail "checker did not execute (exit $rc)"
    return "$rc"
}

# A refusal is exit 1 EXACTLY.  124 is a timeout and >= 128 is a signal, and
# either one satisfies "did not exit 0" while meaning the compiler never
# reached the decision this guard is about - so a compiler that CRASHED on a
# shader it should have refused BY NAME was reported as correct here.  Call
# this wherever a compile's status is captured, whichever way that compile is
# expected to go: it is silent for 0 and for 1 and names anything else.
# Measured: half the guards in this suite that assert a refusal could not tell
# one from a SIGABRT (crash-versus-refusal-status).
refusal_status() {   # $1 rc, $2 what was compiled
    [[ "$1" -eq 124 ]] && fail "$2: the compiler timed out; a timeout is not a refusal"
    [[ "$1" -ge 128 ]] && fail "$2: the compiler died on signal $(( $1 - 128 )); a crash is not a refusal"
    [[ "$1" -eq 0 || "$1" -eq 1 ]] || fail "$2: the compiler exited $1; a refusal is exit 1"
    return 0
}

if [[ -z "$compiler" ]]; then
    compiler="$repo_root/tools/rsx-cg-compiler/build/rsx-cg-compiler"
fi
[[ -x "$compiler" ]] || fail "rsx-cg-compiler not executable: $compiler"

work="${TMPDIR:-/tmp}/ps3dk-register-count-invariant-test.$$"
mkdir -p "$work"
trap 'rm -rf "$work"' EXIT

shaders="$repo_root/tools/rsx-cg-compiler/tests/shaders"

# The regression fixture, generated rather than checked in: sixteen
# independent terms summed into the output.  It DEFINES far more values
# than it holds - which is the shape that made the numbering defect
# refuse - and the established compiler compiles it declaring 4 registers.
lanes=(x y z w)
{
    printf 'void main(float4 c : TEXCOORD0, float4 d : TEXCOORD1, out float4 o : COLOR)\n{\n'
    for i in $(seq 0 15); do
        printf '    float4 t%d = c * %d.125 + d.%s * 0.%d;\n' \
            "$i" "$((i + 1))" "${lanes[$((i % 4))]}" "$((i + 3))"
    done
    printf '    o = t0'
    for i in $(seq 1 15); do printf ' + t%d' "$i"; done
    printf ';\n}\n'
} > "$work/n16.fcg"

compile() {   # $1 source path, $2 tag
    local rc=0
    (
        ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
        timeout "${PS3TC_SHADER_TEST_TIMEOUT:-30s}" "$compiler" \
            -p sce_fp_rsx --emit-container "$work/$2.fpo" "$1"
    ) >"$work/$2.log" 2>&1 || rc=$?
    refusal_status "$rc" "$2"
    [[ "$rc" -eq 124 ]] && fail "$2 timed out"
    if [[ "$rc" -ne 0 ]]; then
        tail -n 20 "$work/$2.log" >&2
        fail "$2 did not compile"
    fi
}

# The generated fixture first: before the numbering fix this refused with
# "program needs 62 temp registers", so its mere compilation is the
# acceptance half of the regression.
compile "$work/n16.fcg" n16

# Same family, second mechanism (axis 3, 2026-09-05): a temp first written as
# an fp16 H register and then promoted to full precision must keep the same R
# slot.  The bad allocator reused the raw H number as an R number, so H10 later
# became R10 instead of R5 and registerCount doubled to 2*distinct-1.
{
    printf 'void main(float4 c : TEXCOORD0, float4 d : TEXCOORD1, out float4 o : COLOR)\n{\n'
    for i in $(seq 0 3); do
        printf '    float4 t%d = c * %d.125 + d.%s * 0.%d;\n' \
            "$i" "$((i + 1))" "${lanes[$((i % 4))]}" "$((i + 3))"
    done
    printf '    float a = step(0.05, c.x);\n'
    printf '    float b = step(d.y, 0.95);\n'
    printf '    o = (t0 + t1 + t2 + t3) * (a * b);\n'
    printf '}\n'
} > "$work/fp16_promote_sparse.fcg"

(
    ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
    timeout "${PS3TC_SHADER_TEST_TIMEOUT:-30s}" env RSX_DUMP_ORDER=1 "$compiler" \
        -p sce_fp_rsx --emit-container "$work/fp16_promote_sparse.fpo" \
        "$work/fp16_promote_sparse.fcg"
) >"$work/fp16_promote_sparse.log" 2>"$work/fp16_promote_sparse.order" || {
    tail -n 20 "$work/fp16_promote_sparse.log" "$work/fp16_promote_sparse.order" >&2
    fail "fp16_promote_sparse did not compile"
}

# Raw fp16 H indices share the FP temp index field with full R indices, and an
# encoded index of 48 or more refuses (H54/H56 measured poisoning the RSX).
# Keep every step value live across the first sum by reading it again with
# that sum as a multiplier. Immediate accumulation can now compile the old
# single-use sum, but cannot discard these shared terms before the second sum.
# The shape stays below the R-slot budget while exceeding raw H63.
{
    printf 'void main(float4 c : TEXCOORD0, out float4 o : COLOR)\n{\n'
    for i in $(seq 0 39); do
        printf '    float s%d = step(0.%02d, c.x + c.y * 0.001);\n' \
            "$i" "$((i + 1))"
    done
    printf '    float v = ('
    for i in $(seq 0 39); do
        [[ "$i" -gt 0 ]] && printf ' + '
        printf 's%d' "$i"
    done
    printf ') * 0.025;\n'
    printf '    float w = ('
    for i in $(seq 0 39); do
        [[ "$i" -gt 0 ]] && printf ' + '
        printf 's%d * v' "$i"
    done
    printf ') * 0.025;\n'
    printf '    o = float4(w, w, w, 1.0);\n}\n'
} > "$work/fp16_raw_limit.fcg"

rc=0
(
    ulimit -v "${PS3TC_SHADER_TEST_VMEM_KB:-262144}"
    timeout "${PS3TC_SHADER_TEST_TIMEOUT:-30s}" "$compiler" \
        -p sce_fp_rsx --emit-container "$work/fp16_raw_limit.fpo" \
        "$work/fp16_raw_limit.fcg"
) >"$work/fp16_raw_limit.log" 2>&1 || rc=$?
refusal_status "$rc" "fp16_raw_limit"
[[ "$rc" -eq 1 ]] || fail "fp16_raw_limit compiled despite reaching raw H64"
[[ ! -e "$work/fp16_raw_limit.fpo" ]] || fail "fp16_raw_limit left a container behind after refusal"
grep -q "usable FP temp index limit of 47" "$work/fp16_raw_limit.log" || {
    tail -n 20 "$work/fp16_raw_limit.log" >&2
    fail "fp16_raw_limit refused for a reason other than raw encoded temp overflow"
}

for stem in fp_normalized_phong_vecinsert_f fp_computed_color_store_f \
            fp_half_cast_f fp_dot4_width_f; do
    [[ -f "$shaders/$stem.cg" ]] || fail "fixture missing: $shaders/$stem.cg"
    compile "$shaders/$stem.cg" "$stem"
done

cat >"$work/check.py" <<'PY'
from pathlib import Path
import struct
import sys

# CgBinaryProgram header, all u32 big-endian:
#   0 profile, 4 revision, 8 totalSize, 12 parameterCount,
#   16 parameterArray, 20 program, 24 ucodeSize, 28 ucode
#
# CgBinaryFragmentProgram at header[program]:
#   0 instructionCount, 4 attributeInputMask, 8 partialTexType,
#   12 texCoordsInputMask (u16), 14 texCoords2D (u16),
#   16 texCoordsCentroid (u16), 18 registerCount (u8), ...
PROGRAM_OFF, UCODE_SIZE_OFF, UCODE_OFF = 20, 24, 28
REGISTER_COUNT_IN_PROGRAM = 18

# hw[0]: bit 0 end, bits 1..6 destination register, bit 7 destination is an
# H (fp16) register - two of which share one R slot - bit 30 no destination.
DST_SHIFT, DST_MASK = 1, 0x3F
HALF_BIT = 1 << 7
NONE_BIT = 1 << 30

FLOOR = 2   # the established compiler's minimum, nv40_emit.h


def be32(blob, off):
    return struct.unpack_from(">I", blob, off)[0]


def unswap(v):
    """On disk the two halfwords of each ucode word are swapped."""
    return ((v >> 16) | ((v & 0xFFFF) << 16)) & 0xFFFFFFFF


paths = sys.argv[1:]
if len(paths) == 2 and paths[0] == "--fixtures-in":
    work = Path(paths[1])
    paths = [str(work / "n16.fpo")] + [str(p) for p in sorted(work.glob("fp_*.fpo"))]
bad = []
for path in paths:
    blob = open(path, "rb").read()
    program = be32(blob, PROGRAM_OFF)
    declared = blob[program + REGISTER_COUNT_IN_PROGRAM]
    ucode_off, ucode_size = be32(blob, UCODE_OFF), be32(blob, UCODE_SIZE_OFF)

    highest = -1
    i = 0
    words = ucode_size // 4
    while i < words:
        w = [unswap(be32(blob, ucode_off + (i + k) * 4)) for k in range(4)]
        # A source of register type CONST (2) names an inline constant
        # block: sixteen bytes of DATA following this instruction, which
        # must not be walked as an opcode.
        consts = sum(1 for s in (1, 2, 3) if (w[s] & 3) == 2)
        if not (w[0] & NONE_BIT):
            reg = (w[0] >> DST_SHIFT) & DST_MASK
            slot = (reg >> 1) if (w[0] & HALF_BIT) else reg
            highest = max(highest, slot)
        i += 4 * (1 + (1 if consts else 0))

    expected = max(FLOOR, highest + 1)
    if declared != expected:
        bad.append("%s: declared registerCount %d, highest R slot written %d "
                   "(expected %d)" % (path.split("/")[-1], declared, highest,
                                      expected))
    if declared >= 48:
        bad.append("%s: declared registerCount %d is at or past the fragment "
                   "budget of 48" % (path.split("/")[-1], declared))

if bad:
    for line in bad:
        sys.stderr.write("FAIL: " + line + "\n")
    sys.exit(1)
print("registerCount == highest written R slot + 1 on %d containers"
      % len(paths))
PY

# SELF-CONTROL, before the checker is believed about anything.
#
# The invariant HELD on the binary this defect was found on - emitDst has
# always derived the count from the highest slot written, and the defect
# was the slot being high - so "the test fails on the old compiler" only
# ever exercised the n16 refusal, never the checker.  A wrong container
# offset or a mis-walked const block would sail through that.
#
# So mutate the byte the checker reads, one up and one down, and require
# it to object to each.  Down is the direction that paints garbage on the
# console and reads identical on RPCS3; up is this defect's direction.
mutate() {   # $1 source container, $2 delta, $3 output
    run_checker - "$1" "$2" "$3" <<'PY'
import struct
import sys

src, delta, dst = sys.argv[1], int(sys.argv[2]), sys.argv[3]
blob = bytearray(open(src, "rb").read())
program = struct.unpack_from(">I", blob, 20)[0]
at = program + 18
blob[at] = (blob[at] + delta) & 0xFF
open(dst, "wb").write(blob)
print("mutated registerCount %+d at container offset %d" % (delta, at))
PY
}

for delta in 1 -1; do
    if [[ "$delta" -gt 0 ]]; then tag=mut_up; else tag=mut_down; fi
    mutate "$work/n16.fpo" "$delta" "$work/$tag.fpo" >/dev/null
    rc=0
    python3 "$work/check.py" "$work/$tag.fpo" >"$work/$tag.log" 2>&1 || rc=$?
    if [[ "$rc" -eq 126 || "$rc" -eq 127 ]]; then
        cat "$work/$tag.log" >&2
        fail "checker did not execute (exit $rc)"
    fi
    [[ "$rc" -ne 0 ]] || fail "checker accepted a registerCount mutated by $delta - it is not reading the field it claims to"
    grep -q "declared registerCount" "$work/$tag.log" \
        || fail "checker rejected the $delta mutation without naming the declared count"
done

# ... and only now on the real containers.
run_checker "$work/check.py" --fixtures-in "$work"

run_checker - "$work/fp16_promote_sparse.fpo" "$work/fp16_promote_sparse.order" <<'PY'
import re
import struct
import sys

container, order = sys.argv[1], sys.argv[2]
blob = open(container, "rb").read()
program = struct.unpack_from(">I", blob, 20)[0]
declared = blob[program + 18]

# The compiler builds the program more than once (plain and with its scalars
# packed, each in up to two orders) and dumps every build's allocation; the
# instruction index restarts at each build.  Virtual register numbers are per
# build, so each build is judged on its own.
builds = []
previous = -1
for line in open(order, encoding="utf-8"):
    m = re.match(r"^alloc\[(\d+)\]\s+op=\d+\s+(?:opName=\S+\s+)?dstOut=(\d+)\s+dstIdx=(-?\d+)\s+dstPhys=(-?\d+)\s+dstFp16=(\d+)", line)
    if not m:
        continue
    index, out, vreg, phys, fp16 = map(int, m.groups())
    if not builds or index <= previous:
        builds.append({})
    previous = index
    if out or vreg < 0 or phys < 0:
        continue
    builds[-1].setdefault(vreg, set()).add((phys, fp16))

builds = [b for b in builds if b]
if not builds:
    raise SystemExit("FAIL: fp16_promote_sparse dumped no allocation")

widest = 0
for number, by_vreg in enumerate(builds):
    if not any(len({f for _, f in writes}) == 2 for writes in by_vreg.values()):
        raise SystemExit("FAIL: fp16_promote_sparse build %d did not exercise "
                         "an H/R promotion" % number)
    bad_promotions = []
    for vreg, writes in sorted(by_vreg.items()):
        slots = {phys >> 1 if fp16 else phys for phys, fp16 in writes}
        if len(slots) != 1:
            bad_promotions.append("v%d writes R slots %s" % (vreg, sorted(slots)))
    if bad_promotions:
        raise SystemExit("FAIL: fp16/full promotion changed R slot in build %d: %s"
                         % (number, ", ".join(bad_promotions)))
    slots = {phys >> 1 if fp16 else phys
             for writes in by_vreg.values() for phys, fp16 in writes}
    if max(slots) + 1 > len(slots) + 1:
        raise SystemExit("FAIL: fp16_promote_sparse build %d numbers its %d "
                         "distinct R slots up to R%d; this is the "
                         "2*distinct-1 sparse numbering failure"
                         % (number, len(slots), max(slots)))
    widest = max(widest, len(slots))

# The emitted program is one of the builds.
if declared > widest + 1:
    raise SystemExit("FAIL: fp16_promote_sparse declared registerCount %d "
                     "for at most %d distinct R slots in any build; this is "
                     "the 2*distinct-1 sparse numbering failure" %
                     (declared, widest))

print("fp16 promotion keeps the same R slot across H-to-R widening")
PY

printf 'PASS: register-count-invariant-test\n'
