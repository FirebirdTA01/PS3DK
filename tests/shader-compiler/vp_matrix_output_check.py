#!/usr/bin/env python3
"""Value, paired VP->FP, and container-record tests for vertex varying matrix outputs.

Exercises:
  - Returned structs, out struct parameters, and bare out parameters
  - float2x2, float3x3, float4x4, float2x3, float3x4, half3x3
  - Row-by-row writes (o.m[0] = ...; o.m[1] = ...;), nested struct members
  - Explicit and implicit neighbours, contiguous gap-skipping allocation, dead implicit outputs
  - COLOR0 2x4 and TEX1 alias bindings, unwritten explicit matrix (isReferenced = 0)
  - Container parent + row records (names, types, resources, semantics, isReferenced) and outputMask
  - Paired VP -> FP evaluation feeding VP matrix outputs straight into FP matrix inputs
  - C5102 / C5121 range & singleton refusals, implicit slot exhaustion, and FP matrix output refusal
"""
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval  # noqa: E402
from vp_pow_vector_check import evaluate as evaluate_vp  # noqa: E402

CG_OUT = 4098
CG_UNDEF = 3256
CG_HPOS = 0x8C3
CG_COL0 = 0x8C5
CG_TEX0 = 0x883
CG_TEXCOORD0 = 0xC94

# CGtype constants
CG_FLOAT2 = 1046
CG_FLOAT3 = 1047
CG_FLOAT4 = 1048
CG_FLOAT2x2 = 1054
CG_FLOAT2x3 = 1055
CG_FLOAT2x4 = 1056
CG_FLOAT3x3 = 1059
CG_FLOAT3x4 = 1060
CG_FLOAT4x4 = 1064

# VP output slot numbers in vp_pow_vector_check:
#   0 = HPOS, 1 = COL0, 2 = COL1, 7+n = TEXCOORDn
VP_OUT_HPOS = 0
VP_OUT_COL0 = 1
VP_OUT_COL1 = 2
VP_OUT_TC0 = 7


def compile_cg(compiler, work, name, prof, src):
    sf = work / f"{name}.cg"
    bf = work / f"{name}.bin"
    sf.write_text(src + "\n", encoding="utf-8")
    bf.unlink(missing_ok=True)
    p = subprocess.run(
        [str(compiler), "-p", prof, "-O1", "--emit-container", str(bf), str(sf)],
        capture_output=True, text=True, timeout=60,
    )
    return p.returncode, (p.stderr or "") + (p.stdout or ""), bf.read_bytes() if bf.is_file() else None


def parse_vp_outputs(blob):
    _prof, _rev, _tot, nparams, hsz, poff, _usz, _uoff = struct.unpack_from(">8I", blob, 0)
    _ic, _islot, _regc, amask, omask, _ = struct.unpack_from(">6I", blob, poff)
    recs = []
    for k in range(nparams):
        b = hsz + 48 * k
        pt, pr, _pv, _pi, no, _do, _eo, so, pd, pno, pref, _psh = struct.unpack_from(">IIIIIIIIiiII", blob, b)
        if pd != CG_OUT:
            continue
        nm = blob[no:blob.index(0, no)].decode("ascii") if no else ""
        sm = blob[so:blob.index(0, so)].decode("ascii") if so else ""
        recs.append((nm, sm, pr, pt, pref, pno & 0xFFFFFFFF))
    return omask, recs


def close_prefix(got, want, n, tol=5e-3):
    if got is None or len(got) < n:
        return False
    for a, b in zip(got[:n], want[:n]):
        if a is None or math.isnan(a) or abs(a - b) > tol * max(1.0, abs(b)):
            return False
    return True


def refusal_status(rc, name):
    """A refusal is exit status 1 exactly; timeouts (124) and signals (<0 or >=128) are named separately."""
    if rc == 124:
        return f"{name}: the compiler timed out (rc=124); a timeout is not a refusal"
    if rc < 0:
        return f"{name}: the compiler died on signal {-rc} (rc={rc}); a crash is not a refusal"
    if rc >= 128:
        return f"{name}: the compiler died on signal {rc - 128} (rc={rc}); a crash is not a refusal"
    if rc != 1:
        return f"{name}: expected refusal exit status 1, got {rc}"
    return None


def tc_omask(*slots):
    m = 0
    for s in slots:
        m |= 1 << (14 + s)
    return m


# Standard VP inputs: ATTR0=pos, ATTR8=t, ATTR9=u
VP_POS = [0.25, -0.5, 0.75, 1.0]
VP_T = [0.5, -0.25, 0.75, 1.25]
VP_U = [-0.75, 1.0, 0.25, -0.5]
VP_IN = {0: VP_POS, 8: VP_T, 9: VP_U}


def vp_cases():
    t, u = VP_T, VP_U
    return [
        # 1. y_vp_out shape: struct return float3x3 : TEXCOORD1
        (
            "ret_3x3_tc1",
            """struct O { float4 p : POSITION; float3x3 m : TEXCOORD1; };
O main(float4 p : POSITION, float4 t : TEXCOORD0) {
    O o; o.p = p; o.m = float3x3(t.xyz, t.yzx, t.zxy); return o;
}""",
            tc_omask(1, 2, 3),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 1: ([t[0], t[1], t[2]], 3),
                VP_OUT_TC0 + 2: ([t[1], t[2], t[0]], 3),
                VP_OUT_TC0 + 3: ([t[2], t[0], t[1]], 3),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3x3, 1),
                ("main.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3, 1),
                ("main.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, CG_FLOAT3, 1),
                ("main.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, CG_FLOAT3, 1),
            ],
        ),
        # 2. struct return float2x2 + explicit neighbour
        (
            "ret_2x2_exp_neigh",
            """struct O { float4 p : POSITION; float2x2 m : TEXCOORD0; float4 n : TEXCOORD2; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.m = float2x2(t.xy, t.zw); o.n = u; return o;
}""",
            tc_omask(0, 1, 2),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 0: ([t[0], t[1]], 2),
                VP_OUT_TC0 + 1: ([t[2], t[3]], 2),
                VP_OUT_TC0 + 2: (u, 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT2x2, 1),
                ("main.m[0]", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT2, 1),
                ("main.m[1]", "TEXCOORD0", CG_TEXCOORD0 + 1, CG_FLOAT2, 1),
                ("main.n", "TEXCOORD2", CG_TEXCOORD0 + 2, CG_FLOAT4, 1),
            ],
        ),
        # 3. struct return float2x2 explicit + implicit neighbour -> n moves to TEXCOORD2
        (
            "ret_2x2_imp_neigh",
            """struct O { float4 p : POSITION; float2x2 m : TEXCOORD0; float4 n; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.m = float2x2(t.xy, t.zw); o.n = u; return o;
}""",
            tc_omask(0, 1, 2),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 0: ([t[0], t[1]], 2),
                VP_OUT_TC0 + 1: ([t[2], t[3]], 2),
                VP_OUT_TC0 + 2: (u, 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT2x2, 1),
                ("main.m[0]", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT2, 1),
                ("main.m[1]", "TEXCOORD0", CG_TEXCOORD0 + 1, CG_FLOAT2, 1),
                ("main.n", "", CG_TEXCOORD0 + 2, CG_FLOAT4, 1),
            ],
        ),
        # 4. struct return implicit float2x2 + implicit neighbour -> m at 0..1, n at 2
        (
            "ret_imp_2x2_imp_n",
            """struct O { float4 p : POSITION; float2x2 m; float4 n; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.m = float2x2(t.xy, t.zw); o.n = u; return o;
}""",
            tc_omask(0, 1, 2),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 0: ([t[0], t[1]], 2),
                VP_OUT_TC0 + 1: ([t[2], t[3]], 2),
                VP_OUT_TC0 + 2: (u, 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "", CG_TEXCOORD0 + 0, CG_FLOAT2x2, 1),
                ("main.m[0]", "", CG_TEXCOORD0 + 0, CG_FLOAT2, 1),
                ("main.m[1]", "", CG_TEXCOORD0 + 1, CG_FLOAT2, 1),
                ("main.n", "", CG_TEXCOORD0 + 2, CG_FLOAT4, 1),
            ],
        ),
        # 5. Contiguous gap skipping: a : TEXCOORD1, implicit float2x2 m -> 2..3, implicit b -> 0
        (
            "ret_gap_tc1_imp_2x2",
            """struct O { float4 p : POSITION; float4 a : TEXCOORD1; float2x2 m; float4 b; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.a = t; o.m = float2x2(t.xy, t.zw); o.b = u; return o;
}""",
            tc_omask(0, 1, 2, 3),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 1: (t, 4),
                VP_OUT_TC0 + 2: ([t[0], t[1]], 2),
                VP_OUT_TC0 + 3: ([t[2], t[3]], 2),
                VP_OUT_TC0 + 0: (u, 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.a", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT4, 1),
                ("main.m", "", CG_TEXCOORD0 + 2, CG_FLOAT2x2, 1),
                ("main.m[0]", "", CG_TEXCOORD0 + 2, CG_FLOAT2, 1),
                ("main.m[1]", "", CG_TEXCOORD0 + 3, CG_FLOAT2, 1),
                ("main.b", "", CG_TEXCOORD0 + 0, CG_FLOAT4, 1),
            ],
        ),
        # 6. struct return float4x4 + neighbour at TEXCOORD4
        (
            "ret_4x4_tc0",
            """struct O { float4 p : POSITION; float4x4 m : TEXCOORD0; float4 n : TEXCOORD4; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.m = float4x4(t, u, t.wzyx, u.yxwz); o.n = t + u; return o;
}""",
            tc_omask(0, 1, 2, 3, 4),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 0: (t, 4),
                VP_OUT_TC0 + 1: (u, 4),
                VP_OUT_TC0 + 2: ([t[3], t[2], t[1], t[0]], 4),
                VP_OUT_TC0 + 3: ([u[1], u[0], u[3], u[2]], 4),
                VP_OUT_TC0 + 4: ([a + b for a, b in zip(t, u)], 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT4x4, 1),
                ("main.m[0]", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT4, 1),
                ("main.m[1]", "TEXCOORD0", CG_TEXCOORD0 + 1, CG_FLOAT4, 1),
                ("main.m[2]", "TEXCOORD0", CG_TEXCOORD0 + 2, CG_FLOAT4, 1),
                ("main.m[3]", "TEXCOORD0", CG_TEXCOORD0 + 3, CG_FLOAT4, 1),
                ("main.n", "TEXCOORD4", CG_TEXCOORD0 + 4, CG_FLOAT4, 1),
            ],
        ),
        # 7. struct return half3x3 : TEXCOORD1
        (
            "ret_half3x3",
            """struct O { float4 p : POSITION; half3x3 m : TEXCOORD1; };
O main(float4 p : POSITION, half4 t : TEXCOORD0) {
    O o; o.p = p; o.m = half3x3(t.xyz, t.yzx, t.zxy); return o;
}""",
            tc_omask(1, 2, 3),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 1: ([t[0], t[1], t[2]], 3),
                VP_OUT_TC0 + 2: ([t[1], t[2], t[0]], 3),
                VP_OUT_TC0 + 3: ([t[2], t[0], t[1]], 3),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3x3, 1),
                ("main.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3, 1),
                ("main.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, CG_FLOAT3, 1),
                ("main.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, CG_FLOAT3, 1),
            ],
        ),
        # 8. Bare out float3x3 : TEXCOORD1
        (
            "bare_out_3x3",
            """void main(float4 p : POSITION, float4 t : TEXCOORD0,
          out float4 op : POSITION, out float3x3 m : TEXCOORD1) {
    op = p; m = float3x3(t.xyz, t.yzx, t.zxy);
}""",
            tc_omask(1, 2, 3),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 1: ([t[0], t[1], t[2]], 3),
                VP_OUT_TC0 + 2: ([t[1], t[2], t[0]], 3),
                VP_OUT_TC0 + 3: ([t[2], t[0], t[1]], 3),
            },
            [
                ("op", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("m", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3x3, 1),
                ("m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3, 1),
                ("m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, CG_FLOAT3, 1),
                ("m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, CG_FLOAT3, 1),
            ],
        ),
        # 9. Bare out implicit matrix + implicit scalar neighbour
        (
            "bare_out_imp_2x3",
            """void main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1,
          out float4 op : POSITION, out float2x3 m, out float4 n) {
    op = p; m = float2x3(t.xyz, u.xyz); n = t;
}""",
            tc_omask(0, 1, 2),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 0: ([t[0], t[1], t[2]], 3),
                VP_OUT_TC0 + 1: ([u[0], u[1], u[2]], 3),
                VP_OUT_TC0 + 2: (t, 4),
            },
            [
                ("op", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("m", "", CG_TEXCOORD0 + 0, CG_FLOAT2x3, 1),
                ("m[0]", "", CG_TEXCOORD0 + 0, CG_FLOAT3, 1),
                ("m[1]", "", CG_TEXCOORD0 + 1, CG_FLOAT3, 1),
                ("n", "", CG_TEXCOORD0 + 2, CG_FLOAT4, 1),
            ],
        ),
        # 10. out struct parameter with float3x3 member
        (
            "out_struct_3x3",
            """struct O { float4 p : POSITION; float3x3 m : TEXCOORD1; };
void main(float4 p : POSITION, float4 t : TEXCOORD0, out O o) {
    o.p = p; o.m = float3x3(t.xyz, t.yzx, t.zxy);
}""",
            tc_omask(1, 2, 3),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 1: ([t[0], t[1], t[2]], 3),
                VP_OUT_TC0 + 2: ([t[1], t[2], t[0]], 3),
                VP_OUT_TC0 + 3: ([t[2], t[0], t[1]], 3),
            },
            [
                ("o.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("o.m", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3x3, 1),
                ("o.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3, 1),
                ("o.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, CG_FLOAT3, 1),
                ("o.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, CG_FLOAT3, 1),
            ],
        ),
        # 11. Struct-flattened input + struct return matrix (takes struct-flattened path in container)
        (
            "struct_in_struct_out_3x4",
            """struct I { float4 p : POSITION; float4 t : TEXCOORD0; float4 u : TEXCOORD1; };
struct O { float4 p : POSITION; float3x4 m : TEXCOORD2; };
O main(I i) {
    O o; o.p = i.p; o.m = float3x4(i.t, i.u, i.t - i.u); return o;
}""",
            tc_omask(2, 3, 4),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 2: (t, 4),
                VP_OUT_TC0 + 3: (u, 4),
                VP_OUT_TC0 + 4: ([a - b for a, b in zip(t, u)], 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD2", CG_TEXCOORD0 + 2, CG_FLOAT3x4, 1),
                ("main.m[0]", "TEXCOORD2", CG_TEXCOORD0 + 2, CG_FLOAT4, 1),
                ("main.m[1]", "TEXCOORD2", CG_TEXCOORD0 + 3, CG_FLOAT4, 1),
                ("main.m[2]", "TEXCOORD2", CG_TEXCOORD0 + 4, CG_FLOAT4, 1),
            ],
        ),
        # 12. COLOR0 2x4 -> COL0 and COL1 (omask = 0x3)
        (
            "color0_2x4",
            """struct O { float4 p : POSITION; float2x4 m : COLOR0; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.m = float2x4(t, u); return o;
}""",
            0x00000003,
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_COL0: (t, 4),
                VP_OUT_COL1: (u, 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "COLOR0", CG_COL0, CG_FLOAT2x4, 1),
                ("main.m[0]", "COLOR0", CG_COL0, CG_FLOAT4, 1),
                ("main.m[1]", "COLOR0", CG_COL0 + 1, CG_FLOAT4, 1),
            ],
        ),
        # 13. Row-by-row write o.m[0] = ..., o.m[1] = ...
        (
            "row_by_row_2x3",
            """struct O { float4 p : POSITION; float2x3 m : TEXCOORD0; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.m = float2x3(0,0,0, 0,0,0); o.m[0] = t.xyz; o.m[1] = u.xyz; return o;
}""",
            tc_omask(0, 1),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 0: ([t[0], t[1], t[2]], 3),
                VP_OUT_TC0 + 1: ([u[0], u[1], u[2]], 3),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT2x3, 1),
                ("main.m[0]", "TEXCOORD0", CG_TEXCOORD0 + 0, CG_FLOAT3, 1),
                ("main.m[1]", "TEXCOORD0", CG_TEXCOORD0 + 1, CG_FLOAT3, 1),
            ],
        ),
        # 14. Unwritten explicit matrix member -> isReferenced = 0 on parent + rows, omask = 0
        (
            "unwritten_mat",
            """struct O { float4 p : POSITION; float2x2 m : TEXCOORD1; };
O main(float4 p : POSITION) {
    O o; o.p = p; return o;
}""",
            0x00000000,
            {
                VP_OUT_HPOS: (VP_POS, 4),
            },
            [
                ("main.p", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main.m", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT2x2, 0),
                ("main.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT2, 0),
                ("main.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, CG_FLOAT2, 0),
            ],
        ),
        # 15. Dead implicit matrix under if(false) does not consume slots for live follower
        (
            "dead_imp_mat_compacts",
            """void main(float4 p : POSITION, float4 t : TEXCOORD0,
          out float4 op : POSITION, out float3x3 dead_m, out float4 live_v) {
    op = p;
    if (false) dead_m = float3x3(t.xyz, t.yzx, t.zxy);
    live_v = t;
}""",
            tc_omask(0),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 0: (t, 4),
            },
            [
                ("op", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("dead_m", "", CG_UNDEF, CG_FLOAT3x3, 0),
                ("dead_m[0]", "", CG_UNDEF, CG_FLOAT3, 0),
                ("dead_m[1]", "", CG_UNDEF, CG_FLOAT3, 0),
                ("dead_m[2]", "", CG_UNDEF, CG_FLOAT3, 0),
                ("live_v", "", CG_TEXCOORD0 + 0, CG_FLOAT4, 1),
            ],
        ),
        # 16. Direct matrix return (no struct): emits parent `main` + row records `main[0..1]`
        (
            "direct_ret_2x2",
            """float2x2 main(float4 p : POSITION, float4 t : TEXCOORD0, out float4 op : POSITION) : TEXCOORD2 {
    op = p; return float2x2(t.xy, t.zw);
}""",
            tc_omask(2, 3),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 2: ([t[0], t[1]], 2),
                VP_OUT_TC0 + 3: ([t[2], t[3]], 2),
            },
            [
                ("op", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main", "TEXCOORD2", CG_TEXCOORD0 + 2, CG_FLOAT2x2, 1),
                ("main[0]", "TEXCOORD2", CG_TEXCOORD0 + 2, CG_FLOAT2, 1),
                ("main[1]", "TEXCOORD2", CG_TEXCOORD0 + 3, CG_FLOAT2, 1),
            ],
        ),
        # 17. Direct matrix return with struct input (struct-flattened path)
        (
            "direct_ret_struct_in_2x3",
            """struct I { float4 p : POSITION; float4 t : TEXCOORD0; float4 u : TEXCOORD1; };
float2x3 main(I i, out float4 op : POSITION) : TEXCOORD1 {
    op = i.p; return float2x3(i.t.xyz, i.u.xyz);
}""",
            tc_omask(1, 2),
            {
                VP_OUT_HPOS: (VP_POS, 4),
                VP_OUT_TC0 + 1: ([t[0], t[1], t[2]], 3),
                VP_OUT_TC0 + 2: ([u[0], u[1], u[2]], 3),
            },
            [
                ("op", "POSITION", CG_HPOS, CG_FLOAT4, 1),
                ("main", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT2x3, 1),
                ("main[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, CG_FLOAT3, 1),
                ("main[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, CG_FLOAT3, 1),
            ],
        ),
    ]


def paired_vp_fp_cases():
    t, u = VP_T, VP_U
    return [
        # Pair 1: float2x2 + neighbour
        (
            "pair_2x2",
            """struct O { float4 p : POSITION; float2x2 m : TEXCOORD0; float4 v : TEXCOORD2; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.m = float2x2(t.xy, u.xy); o.v = t; return o;
}""",
            """struct I { float2x2 m : TEXCOORD0; float4 v : TEXCOORD2; };
float4 main(I i) : COLOR {
    float2 r = mul(i.m, i.v.zw);
    return float4(r.x, r.y, i.m[0].y, i.m[1].x);
}""",
            [t[0] * t[2] + t[1] * t[3], u[0] * t[2] + u[1] * t[3], t[1], u[0]],
        ),
        # Pair 2: float3x3 (y_vp_out -> FP mul)
        (
            "pair_3x3",
            """struct O { float4 p : POSITION; float3x3 m : TEXCOORD1; float4 v : TEXCOORD0; };
O main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1) {
    O o; o.p = p; o.v = u; o.m = float3x3(t.xyz, u.xyz, t.wzy); return o;
}""",
            """struct I { float4 v : TEXCOORD0; float3x3 m : TEXCOORD1; };
float4 main(I i) : COLOR {
    return float4(mul(i.m, i.v.xyz), i.v.w);
}""",
            [
                t[0] * u[0] + t[1] * u[1] + t[2] * u[2],
                u[0] * u[0] + u[1] * u[1] + u[2] * u[2],
                t[3] * u[0] + t[2] * u[1] + t[1] * u[2],
                u[3],
            ],
        ),
        # Pair 3: float4x4 + neighbour via out struct
        (
            "pair_4x4",
            """struct O { float4 p : POSITION; float4x4 m : TEXCOORD0; float4 v : TEXCOORD4; };
void main(float4 p : POSITION, float4 t : TEXCOORD0, float4 u : TEXCOORD1, out O o) {
    o.p = p; o.m = float4x4(t, u, t + u, t - u); o.v = u;
}""",
            """float4 main(float4x4 m : TEXCOORD0, float4 v : TEXCOORD4) : COLOR {
    return mul(m, v);
}""",
            [
                sum(a * b for a, b in zip(t, u)),
                sum(a * b for a, b in zip(u, u)),
                sum((a + b) * b for a, b in zip(t, u)),
                sum((a - b) * b for a, b in zip(t, u)),
            ],
        ),
        # Pair 4: half3x3
        (
            "pair_half3x3",
            """struct O { float4 p : POSITION; half3x3 m : TEXCOORD0; half4 v : TEXCOORD3; };
O main(float4 p : POSITION, half4 t : TEXCOORD0, half4 u : TEXCOORD1) {
    O o; o.p = p; o.m = half3x3(t.xyz, u.xyz, t.zyx); o.v = u; return o;
}""",
            """float4 main(half3x3 m : TEXCOORD0, half4 v : TEXCOORD3) : COLOR {
    return float4(mul(m, v.xyz), v.w);
}""",
            [
                t[0] * u[0] + t[1] * u[1] + t[2] * u[2],
                u[0] * u[0] + u[1] * u[1] + u[2] * u[2],
                t[2] * u[0] + t[1] * u[1] + t[0] * u[2],
                u[3],
            ],
        ),
    ]


def refusal_cases():
    return [
        (
            "refuse_tc8_3x3",
            "sce_vp_rsx",
            """struct O { float4 p : POSITION; float3x3 m : TEXCOORD8; };
O main(float4 p : POSITION, float4 t : TEXCOORD0) { O o; o.p = p; o.m = float3x3(t.xyz, t.yzx, t.zxy); return o; }""",
            "C5102",
        ),
        (
            "refuse_color0_3x4",
            "sce_vp_rsx",
            """struct O { float4 p : POSITION; float3x4 m : COLOR0; };
O main(float4 p : POSITION, float4 t : TEXCOORD0) { O o; o.p = p; o.m = float3x4(t, t.wzyx, t.xyzw); return o; }""",
            "C5102",
        ),
        (
            "refuse_pos_2x2",
            "sce_vp_rsx",
            """struct O { float2x2 m : POSITION; };
O main(float4 t : TEXCOORD0) { O o; o.m = float2x2(t.xy, t.zw); return o; }""",
            "C5121",
        ),
        (
            "refuse_unwritten_tc8_3x3",
            "sce_vp_rsx",
            """struct O { float4 p : POSITION; float3x3 m : TEXCOORD8; };
O main(float4 p : POSITION) { O o; o.p = p; return o; }""",
            "C5102",
        ),
        (
            "refuse_imp_overflow",
            "sce_vp_rsx",
            """struct O { float4 p : POSITION; float4x4 a; float4x4 b; float3x3 c; };
O main(float4 p : POSITION, float4 t : TEXCOORD0) {
    O o; o.p = p; o.a = float4x4(t,t,t,t); o.b = float4x4(t,t,t,t); o.c = float3x3(t.xyz,t.xyz,t.xyz); return o;
}""",
            "no free TEXCOORD",
        ),
        (
            "refuse_fp_matrix_out",
            "sce_fp_rsx",
            """struct O { float2x4 m : COLOR0; };
O main(float4 t : TEXCOORD0) { O o; o.m = float2x4(t, t); return o; }""",
            "matrix output",
        ),
    ]


def main():
    if len(sys.argv) != 2:
        print("usage: vp_matrix_output_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = Path(sys.argv[1])
    failures = 0
    total = 0

    with tempfile.TemporaryDirectory(prefix="vp_mat_out_") as td:
        work = Path(td)

        # 1. VP standalone value + omask + container record checks
        for name, src, exp_omask, exp_outs, exp_recs in vp_cases():
            total += 1
            rc, log, blob = compile_cg(compiler, work, name, "sce_vp_rsx", src)
            if rc != 0 or not blob:
                print(f"FAIL {name}: compile failed rc={rc}: {log.strip()[:200]}")
                failures += 1
                continue
            omask, recs = parse_vp_outputs(blob)
            if omask != exp_omask:
                print(f"FAIL {name}: omask got={omask:#010x} want={exp_omask:#010x}")
                failures += 1
                continue
            got_recs = [(nm, sm, pr, pt, pref) for nm, sm, pr, pt, pref, _ in recs]
            if got_recs != exp_recs:
                print(f"FAIL {name}: records mismatch\n  got ={got_recs}\n  want={exp_recs}")
                failures += 1
                continue
            vouts = evaluate_vp(blob, {}, inputs=VP_IN, binary32=True, predication=True, branches=True, indexed_constants=True)
            bad = False
            for slot, (want, n) in exp_outs.items():
                got = vouts.get(slot)
                if not close_prefix(got, want, n):
                    print(f"FAIL {name}: out[{slot}] got={got} want={want[:n]}")
                    bad = True
            if bad:
                failures += 1

        # 2. Paired VP -> FP end-to-end checks
        for name, vp_src, fp_src, want_color in paired_vp_fp_cases():
            total += 1
            rc1, log1, vblob = compile_cg(compiler, work, name + "_vp", "sce_vp_rsx", vp_src)
            rc2, log2, fblob = compile_cg(compiler, work, name + "_fp", "sce_fp_rsx", fp_src)
            if rc1 != 0 or not vblob:
                print(f"FAIL {name}: VP compile failed: {log1.strip()[:200]}")
                failures += 1
                continue
            if rc2 != 0 or not fblob:
                print(f"FAIL {name}: FP compile failed: {log2.strip()[:200]}")
                failures += 1
                continue
            vouts = evaluate_vp(vblob, {}, inputs=VP_IN, binary32=True, predication=True, branches=True, indexed_constants=True)
            fp_in = {}
            for k in range(10):
                if (VP_OUT_TC0 + k) in vouts:
                    fp_in[f"TEX{k}"] = [0.0 if x is None else x for x in vouts[VP_OUT_TC0 + k]]
            got = fp_eval.evaluate(fblob, fp_in)
            if not close_prefix(got, want_color, 4):
                print(f"FAIL {name}: paired VP->FP color got={got} want={want_color}")
                failures += 1

        # 3. Refusal checks (exact exit 1, timeout 124 and signal <0/>=128 named separately)
        assert refusal_status(1, "ctrl") is None
        assert "timed out" in refusal_status(124, "ctrl")
        assert "signal" in refusal_status(134, "ctrl")
        assert "signal" in refusal_status(-6, "ctrl")
        assert "expected refusal exit status 1" in refusal_status(0, "ctrl")
        assert "expected refusal exit status 1" in refusal_status(2, "ctrl")

        for name, prof, src, needle in refusal_cases():
            total += 1
            rc, log, blob = compile_cg(compiler, work, name, prof, src)
            err = refusal_status(rc, name)
            if err is not None:
                print(f"FAIL {err}; log={log.strip()[:200]}")
                failures += 1
            elif blob is not None:
                print(f"FAIL {name}: refused (rc=1) but wrote output container")
                failures += 1
            elif needle.lower() not in log.lower():
                print(f"FAIL {name}: refused (rc=1) but missing '{needle}' in: {log.strip()[:200]}")
                failures += 1

    print(f"vp_matrix_output_check: {total - failures}/{total} passed")
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
