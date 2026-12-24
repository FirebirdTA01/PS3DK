#!/usr/bin/env python3
"""Value and container-record tests for varying matrix inputs (both profiles).

Exercises struct members and bare parameters across 2x2, 3x3, 4x4, and 3x4
matrices in float and half precision on both sce_fp_rsx and sce_vp_rsx:
  - row reads, element reads ([r][c] and ._mRC), mul(m, v) and mul(v, m)
  - local copy and helper call passing a varying matrix
  - explicit and implicit neighbours (including gap skipping)
  - container parent + row records (names, resources, isReferenced)
  - C5102 overflow refusals and non-constant row-index refusal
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

CG_IN = 4097
CG_UNDEF = 3256
CG_NO_ATTR = 3256
CG_TEXCOORD0 = 3220
CG_COLOR0 = 2757
CG_ATTR0 = 2113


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


def input_records(blob):
    prof, _rev, _tot, nparams, hsz, _poff, _usz, _uoff = struct.unpack_from(">8I", blob, 0)
    out = []
    for k in range(nparams):
        b = hsz + 48 * k
        pt, pr, _pv, _pi, no, _do, _eo, so, pd, _pno, pref, _psh = struct.unpack_from(">IIIIIIIIiiII", blob, b)
        if pd != CG_IN:
            continue
        nm = blob[no:blob.index(0, no)].decode("ascii") if no else ""
        if nm.startswith("internal-constant"):
            continue
        sm = blob[so:blob.index(0, so)].decode("ascii") if so else ""
        out.append((nm, sm, pr, pt, pref))
    return out


def close4(got, want, tol=5e-3):
    if got is None or len(got) != 4:
        return False
    return all(not math.isnan(a) and abs(a - b) <= tol * max(1.0, abs(b)) for a, b in zip(got, want))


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


def fp_tc_inputs():
    # Distinct, non-collinear values exact in binary16 and binary32.
    return {
        "TEX0": [0.25, -0.5, 0.75, 1.0],
        "TEX1": [1.0, 0.5, -0.25, 0.75],
        "TEX2": [-0.5, 1.25, 0.5, -0.25],
        "TEX3": [0.75, -0.25, 1.5, 0.5],
        "TEX4": [-1.0, 0.75, -0.5, 1.25],
        "TEX5": [0.5, -1.0, 0.25, -0.75],
        "TEX6": [1.25, 0.25, -0.75, 0.5],
        "TEX7": [-0.25, 0.5, 1.0, -0.5],
        "TEX8": [0.5, 0.75, -1.0, 0.25],
        "TEX9": [-0.75, -0.5, 0.25, 1.5],
        "COL0": [0.5, 0.25, -0.5, 1.0],
        "COL1": [-0.25, 0.75, 0.5, 0.25],
    }


def vp_attr_inputs():
    return {
        0: [0.5, -0.5, 0.25, 1.0],
        1: [0.25, -0.5, 0.75, 1.0],
        2: [1.0, 0.5, -0.25, 0.75],
        3: [-0.5, 1.25, 0.5, -0.25],
        4: [0.75, -0.25, 1.5, 0.5],
        5: [-1.0, 0.75, -0.5, 1.25],
        6: [0.5, -1.0, 0.25, -0.75],
        7: [1.25, 0.25, -0.75, 0.5],
        8: [0.25, -0.5, 0.75, 1.0],    # TEXCOORD0
        9: [1.0, 0.5, -0.25, 0.75],    # TEXCOORD1
        10: [-0.5, 1.25, 0.5, -0.25],  # TEXCOORD2
        11: [0.75, -0.25, 1.5, 0.5],   # TEXCOORD3
        12: [-1.0, 0.75, -0.5, 1.25],  # TEXCOORD4
        13: [0.5, -1.0, 0.25, -0.75],  # TEXCOORD5
        14: [1.25, 0.25, -0.75, 0.5],  # TEXCOORD6
        15: [-0.25, 0.5, 1.0, -0.5],   # TEXCOORD7
    }


def mv(rows, v, cols):
    return [sum(r[c] * v[c] for c in range(cols)) for r in rows]


def vm(v, rows, cols):
    return [sum(v[r] * rows[r][c] for r in range(len(rows))) for c in range(cols)]


def main():
    if len(sys.argv) < 2:
        print("usage: varying_matrix_input_check.py <compiler>", file=sys.stderr)
        return 2
    compiler = Path(sys.argv[1])
    ft = fp_tc_inputs()
    va = vp_attr_inputs()

    fp_cases = [
        ("fp_row_2x2",
         "struct I { float2x2 m : TEXCOORD1; }; float4 main(I i) : COLOR { return float4(i.m[0], i.m[1]); }",
         [("i.m", "TEXCOORD1", CG_TEXCOORD0 + 1, 1), ("i.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, 1),
          ("i.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, 1)],
         [ft["TEX1"][0], ft["TEX1"][1], ft["TEX2"][0], ft["TEX2"][1]]),

        ("fp_row_3x3",
         "struct I { float3x3 m : TEXCOORD1; }; float4 main(I i) : COLOR { return float4(i.m[0] + i.m[1]*2.0 + i.m[2]*4.0, 1.0); }",
         [("i.m", "TEXCOORD1", CG_TEXCOORD0 + 1, 1), ("i.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, 1),
          ("i.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, 1), ("i.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, 1)],
         [ft["TEX1"][j] + 2 * ft["TEX2"][j] + 4 * ft["TEX3"][j] for j in range(3)] + [1.0]),

        ("fp_row_4x4",
         "struct I { float4x4 m : TEXCOORD1; }; float4 main(I i) : COLOR { return i.m[0] + i.m[1]*2.0 + i.m[2]*4.0 + i.m[3]*8.0; }",
         [("i.m", "TEXCOORD1", CG_TEXCOORD0 + 1, 1), ("i.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, 1),
          ("i.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, 1), ("i.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, 1),
          ("i.m[3]", "TEXCOORD1", CG_TEXCOORD0 + 4, 1)],
         [ft["TEX1"][j] + 2 * ft["TEX2"][j] + 4 * ft["TEX3"][j] + 8 * ft["TEX4"][j] for j in range(4)]),

        ("fp_elem_idx_3x3",
         "struct I { float3x3 m : TEXCOORD1; }; float4 main(I i) : COLOR { return float4(i.m[0][0], i.m[1][2], i.m[2][1], 1.0); }",
         None, [ft["TEX1"][0], ft["TEX2"][2], ft["TEX3"][1], 1.0]),

        ("fp_elem_swz_3x3",
         "struct I { float3x3 m : TEXCOORD1; }; float4 main(I i) : COLOR { return float4(i.m._m00, i.m._m12, i.m._m21, 1.0); }",
         None, [ft["TEX1"][0], ft["TEX2"][2], ft["TEX3"][1], 1.0]),

        ("fp_mul_mv_2x2",
         "struct I { float2x2 m : TEXCOORD1; float2 v : TEXCOORD0; }; float4 main(I i) : COLOR { return float4(mul(i.m, i.v), 0.0, 1.0); }",
         None, mv([ft["TEX1"], ft["TEX2"]], ft["TEX0"], 2) + [0.0, 1.0]),

        ("fp_mul_vm_2x2",
         "struct I { float2x2 m : TEXCOORD1; float2 v : TEXCOORD0; }; float4 main(I i) : COLOR { return float4(mul(i.v, i.m), 0.0, 1.0); }",
         None, vm(ft["TEX0"], [ft["TEX1"], ft["TEX2"]], 2) + [0.0, 1.0]),

        ("fp_mul_mv_3x3",
         "struct I { float3x3 m : TEXCOORD1; float3 v : TEXCOORD0; }; float4 main(I i) : COLOR { return float4(mul(i.m, i.v), 1.0); }",
         None, mv([ft["TEX1"], ft["TEX2"], ft["TEX3"]], ft["TEX0"], 3) + [1.0]),

        ("fp_mul_vm_3x3",
         "struct I { float3x3 m : TEXCOORD1; float3 v : TEXCOORD0; }; float4 main(I i) : COLOR { return float4(mul(i.v, i.m), 1.0); }",
         None, vm(ft["TEX0"], [ft["TEX1"], ft["TEX2"], ft["TEX3"]], 3) + [1.0]),

        ("fp_mul_mv_4x4",
         "struct I { float4x4 m : TEXCOORD1; float4 v : TEXCOORD0; }; float4 main(I i) : COLOR { return mul(i.m, i.v); }",
         None, mv([ft["TEX1"], ft["TEX2"], ft["TEX3"], ft["TEX4"]], ft["TEX0"], 4)),

        ("fp_mul_vm_4x4",
         "struct I { float4x4 m : TEXCOORD1; float4 v : TEXCOORD0; }; float4 main(I i) : COLOR { return mul(i.v, i.m); }",
         None, vm(ft["TEX0"], [ft["TEX1"], ft["TEX2"], ft["TEX3"], ft["TEX4"]], 4)),

        ("fp_mul_mv_3x4",
         "struct I { float3x4 m : TEXCOORD1; float4 v : TEXCOORD0; }; float4 main(I i) : COLOR { return float4(mul(i.m, i.v), 1.0); }",
         None, mv([ft["TEX1"], ft["TEX2"], ft["TEX3"]], ft["TEX0"], 4) + [1.0]),

        ("fp_mul_vm_3x4",
         "struct I { float3x4 m : TEXCOORD1; float3 v : TEXCOORD0; }; float4 main(I i) : COLOR { return mul(i.v, i.m); }",
         None, vm(ft["TEX0"], [ft["TEX1"], ft["TEX2"], ft["TEX3"]], 4)),

        ("fp_neigh_exp_3x3",
         "struct I { float4 pre : TEXCOORD0; float3x3 m : TEXCOORD1; float4 post : TEXCOORD4; }; "
         "float4 main(I i) : COLOR { return i.pre + float4(i.m[0] + i.m[1] + i.m[2], 0.0) + i.post; }",
         [("i.pre", "TEXCOORD0", CG_TEXCOORD0 + 0, 1),
          ("i.m", "TEXCOORD1", CG_TEXCOORD0 + 1, 1), ("i.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, 1),
          ("i.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, 1), ("i.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, 1),
          ("i.post", "TEXCOORD4", CG_TEXCOORD0 + 4, 1)],
         [ft["TEX0"][j] + (ft["TEX1"][j] + ft["TEX2"][j] + ft["TEX3"][j] if j < 3 else 0.0) + ft["TEX4"][j] for j in range(4)]),

        ("fp_neigh_mix_implicit_post",
         "struct I { float4 pre : TEXCOORD0; float3x3 m : TEXCOORD1; float4 post; }; "
         "float4 main(I i) : COLOR { return i.pre + float4(i.m[0] + i.m[1] + i.m[2], 0.0) + i.post; }",
         [("i.pre", "TEXCOORD0", CG_TEXCOORD0 + 0, 1),
          ("i.m", "TEXCOORD1", CG_TEXCOORD0 + 1, 1), ("i.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, 1),
          ("i.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, 1), ("i.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, 1),
          ("i.post", "", CG_TEXCOORD0 + 4, 1)],
         [ft["TEX0"][j] + (ft["TEX1"][j] + ft["TEX2"][j] + ft["TEX3"][j] if j < 3 else 0.0) + ft["TEX4"][j] for j in range(4)]),

        ("fp_neigh_all_implicit",
         "struct I { float4 pre; float3x3 m; float4 post; }; "
         "float4 main(I i) : COLOR { return i.pre + float4(i.m[0] + i.m[1] + i.m[2], 0.0) + i.post; }",
         [("i.pre", "", CG_TEXCOORD0 + 0, 1),
          ("i.m", "", CG_TEXCOORD0 + 1, 1), ("i.m[0]", "", CG_TEXCOORD0 + 1, 1),
          ("i.m[1]", "", CG_TEXCOORD0 + 2, 1), ("i.m[2]", "", CG_TEXCOORD0 + 3, 1),
          ("i.post", "", CG_TEXCOORD0 + 4, 1)],
         [ft["TEX0"][j] + (ft["TEX1"][j] + ft["TEX2"][j] + ft["TEX3"][j] if j < 3 else 0.0) + ft["TEX4"][j] for j in range(4)]),

        ("fp_gap_skip_tc1",
         "struct I { float4 x : TEXCOORD1; float3x3 m; float4 y; }; "
         "float4 main(I i) : COLOR { return i.x + float4(i.m[0] + i.m[1] + i.m[2], 0.0) + i.y; }",
         [("i.x", "TEXCOORD1", CG_TEXCOORD0 + 1, 1),
          ("i.m", "", CG_TEXCOORD0 + 2, 1), ("i.m[0]", "", CG_TEXCOORD0 + 2, 1),
          ("i.m[1]", "", CG_TEXCOORD0 + 3, 1), ("i.m[2]", "", CG_TEXCOORD0 + 4, 1),
          ("i.y", "", CG_TEXCOORD0 + 0, 1)],
         [ft["TEX1"][j] + (ft["TEX2"][j] + ft["TEX3"][j] + ft["TEX4"][j] if j < 3 else 0.0) + ft["TEX0"][j] for j in range(4)]),

        ("fp_half_row_3x3",
         "struct I { half3x3 m : TEXCOORD1; }; half4 main(I i) : COLOR { return half4(i.m[0] + i.m[1] + i.m[2], (half)1.0); }",
         None, [ft["TEX1"][j] + ft["TEX2"][j] + ft["TEX3"][j] for j in range(3)] + [1.0]),

        ("fp_half_mul_3x3",
         "struct I { half3x3 m : TEXCOORD1; half3 v : TEXCOORD0; }; half4 main(I i) : COLOR { return half4(mul(i.m, i.v), (half)1.0); }",
         None, mv([ft["TEX1"], ft["TEX2"], ft["TEX3"]], ft["TEX0"], 3) + [1.0]),

        ("fp_bare_param_3x3",
         "float4 main(float3x3 m : TEXCOORD1, float4 post) : COLOR { return float4(m[0] + m[1]*2.0 + m[2]*4.0, 0.0) + post; }",
         [("m", "TEXCOORD1", CG_TEXCOORD0 + 1, 1), ("m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, 1),
          ("m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, 1), ("m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, 1),
          ("post", "", CG_TEXCOORD0 + 0, 1)],
         [(ft["TEX1"][j] + 2 * ft["TEX2"][j] + 4 * ft["TEX3"][j] if j < 3 else 0.0) + ft["TEX0"][j] for j in range(4)]),

        ("fp_local_copy_and_helper",
         "struct I { float3x3 m : TEXCOORD1; float3 v : TEXCOORD0; }; "
         "float3 apply(float3x3 a, float3 b) { return mul(a, b); } "
         "float4 main(I i) : COLOR { float3x3 lm = i.m; return float4(apply(lm, i.v), 1.0); }",
         None, mv([ft["TEX1"], ft["TEX2"], ft["TEX3"]], ft["TEX0"], 3) + [1.0]),

        ("fp_tc6_4x4",
         "struct I { float4x4 m : TEXCOORD6; }; float4 main(I i) : COLOR { return i.m[0] + i.m[1] + i.m[2] + i.m[3]; }",
         [("i.m", "TEXCOORD6", CG_TEXCOORD0 + 6, 1), ("i.m[0]", "TEXCOORD6", CG_TEXCOORD0 + 6, 1),
          ("i.m[1]", "TEXCOORD6", CG_TEXCOORD0 + 7, 1), ("i.m[2]", "TEXCOORD6", CG_TEXCOORD0 + 8, 1),
          ("i.m[3]", "TEXCOORD6", CG_TEXCOORD0 + 9, 1)],
         [ft["TEX6"][j] + ft["TEX7"][j] + ft["TEX8"][j] + ft["TEX9"][j] for j in range(4)]),

        ("fp_col0_2x2",
         "struct I { float2x2 m : COLOR0; }; float4 main(I i) : COLOR { return float4(i.m[0], i.m[1]); }",
         [("i.m", "COLOR0", CG_COLOR0, 1), ("i.m[0]", "COLOR0", CG_COLOR0, 1),
          ("i.m[1]", "COLOR0", CG_COLOR0 + 1, 1)],
         [ft["COL0"][0], ft["COL0"][1], ft["COL1"][0], ft["COL1"][1]]),

        ("fp_unread_implicit_mat",
         "struct I { float4 a; float3x3 m; float4 b; }; float4 main(I i) : COLOR { return i.a + i.b; }",
         [("i.a", "", CG_TEXCOORD0 + 0, 1),
          ("i.m", "", CG_UNDEF, 0), ("i.m[0]", "", CG_UNDEF, 0),
          ("i.m[1]", "", CG_UNDEF, 0), ("i.m[2]", "", CG_UNDEF, 0),
          ("i.b", "", CG_TEXCOORD0 + 1, 1)],
         [ft["TEX0"][j] + ft["TEX1"][j] for j in range(4)]),

        ("fp_unread_explicit_mat_reserves_rows",
         "struct I { float4 a : TEXCOORD0; float3x3 m : TEXCOORD1; float4 b; }; float4 main(I i) : COLOR { return i.a + i.b; }",
         [("i.a", "TEXCOORD0", CG_TEXCOORD0 + 0, 1),
          ("i.m", "TEXCOORD1", CG_TEXCOORD0 + 1, 0), ("i.m[0]", "TEXCOORD1", CG_TEXCOORD0 + 1, 0),
          ("i.m[1]", "TEXCOORD1", CG_TEXCOORD0 + 2, 0), ("i.m[2]", "TEXCOORD1", CG_TEXCOORD0 + 3, 0),
          ("i.b", "", CG_TEXCOORD0 + 4, 1)],
         [ft["TEX0"][j] + ft["TEX4"][j] for j in range(4)]),

        ("fp_tex2_alias",
         "struct I { float2x4 m : TEX2; float4 a; }; float4 main(I i) : COLOR { return i.m[0] + i.m[1] * 2.0 + i.a; }",
         [("i.m", "TEX2", CG_TEXCOORD0 + 2, 1), ("i.m[0]", "TEX2", CG_TEXCOORD0 + 2, 1),
          ("i.m[1]", "TEX2", CG_TEXCOORD0 + 3, 1), ("i.a", "", CG_TEXCOORD0 + 0, 1)],
         [ft["TEX2"][j] + 2 * ft["TEX3"][j] + ft["TEX0"][j] for j in range(4)]),

        ("fp_tex0_alias_neigh",
         "struct I { float2x4 m : TEX0; float4 a; }; float4 main(I i) : COLOR { return i.m[0] + i.m[1] * 2.0 + i.a; }",
         [("i.m", "TEX0", CG_TEXCOORD0 + 0, 1), ("i.m[0]", "TEX0", CG_TEXCOORD0 + 0, 1),
          ("i.m[1]", "TEX0", CG_TEXCOORD0 + 1, 1), ("i.a", "", CG_TEXCOORD0 + 2, 1)],
         [ft["TEX0"][j] + 2 * ft["TEX1"][j] + ft["TEX2"][j] for j in range(4)]),

        ("fp_col0_alias",
         "struct I { float2x4 m : COL0; }; float4 main(I i) : COLOR { return i.m[0] + i.m[1] * 2.0; }",
         [("i.m", "COL0", CG_COLOR0 + 0, 1), ("i.m[0]", "COL0", CG_COLOR0 + 0, 1),
          ("i.m[1]", "COL0", CG_COLOR0 + 1, 1)],
         [ft["COL0"][j] + 2 * ft["COL1"][j] for j in range(4)]),
    ]

    vp_cases = [
        ("vp_row_2x2",
         "struct I { float4 p : POSITION; float2x2 m : TEXCOORD1; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(i.m[0], i.m[1]); }",
         [("i.p", "POSITION", CG_ATTR0 + 0, 1),
          ("i.m", "TEXCOORD1", CG_ATTR0 + 9, 1), ("i.m[0]", "TEXCOORD1", CG_ATTR0 + 9, 1),
          ("i.m[1]", "TEXCOORD1", CG_ATTR0 + 10, 1)],
         [va[9][0], va[9][1], va[10][0], va[10][1]]),

        ("vp_row_3x3",
         "struct I { float4 p : POSITION; float3x3 m : TEXCOORD1; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(i.m[0] + i.m[1]*2.0 + i.m[2]*4.0, 1.0); }",
         [("i.p", "POSITION", CG_ATTR0 + 0, 1),
          ("i.m", "TEXCOORD1", CG_ATTR0 + 9, 1), ("i.m[0]", "TEXCOORD1", CG_ATTR0 + 9, 1),
          ("i.m[1]", "TEXCOORD1", CG_ATTR0 + 10, 1), ("i.m[2]", "TEXCOORD1", CG_ATTR0 + 11, 1)],
         [va[9][j] + 2 * va[10][j] + 4 * va[11][j] for j in range(3)] + [1.0]),

        ("vp_row_4x4",
         "struct I { float4 p : POSITION; float4x4 m : TEXCOORD1; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = i.m[0] + i.m[1]*2.0 + i.m[2]*4.0 + i.m[3]*8.0; }",
         None, [va[9][j] + 2 * va[10][j] + 4 * va[11][j] + 8 * va[12][j] for j in range(4)]),

        ("vp_elem_idx_3x3",
         "struct I { float4 p : POSITION; float3x3 m : TEXCOORD1; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(i.m[0][0], i.m[1][2], i.m[2][1], 1.0); }",
         None, [va[9][0], va[10][2], va[11][1], 1.0]),

        ("vp_elem_swz_3x3",
         "struct I { float4 p : POSITION; float3x3 m : TEXCOORD1; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(i.m._m00, i.m._m12, i.m._m21, 1.0); }",
         None, [va[9][0], va[10][2], va[11][1], 1.0]),

        ("vp_mul_mv_3x3",
         "struct I { float4 p : POSITION; float3x3 m : TEXCOORD1; float3 v : TEXCOORD0; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(mul(i.m, i.v), 1.0); }",
         None, mv([va[9], va[10], va[11]], va[8], 3) + [1.0]),

        ("vp_mul_vm_3x3",
         "struct I { float4 p : POSITION; float3x3 m : TEXCOORD1; float3 v : TEXCOORD0; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(mul(i.v, i.m), 1.0); }",
         None, vm(va[8], [va[9], va[10], va[11]], 3) + [1.0]),

        ("vp_mul_mv_3x4",
         "struct I { float4 p : POSITION; float3x4 m : TEXCOORD1; float4 v : TEXCOORD0; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(mul(i.m, i.v), 1.0); }",
         None, mv([va[9], va[10], va[11]], va[8], 4) + [1.0]),

        ("vp_neigh_imp_3x3",
         "struct I { float4 p : POSITION; float4 pre; float3x3 m; float4 post; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = i.pre + float4(i.m[0] + i.m[1] + i.m[2], 0.0) + i.post; }",
         [("i.p", "POSITION", CG_ATTR0 + 0, 1), ("i.pre", "", CG_ATTR0 + 1, 1),
          ("i.m", "", CG_ATTR0 + 2, 1), ("i.m[0]", "", CG_ATTR0 + 2, 1),
          ("i.m[1]", "", CG_ATTR0 + 3, 1), ("i.m[2]", "", CG_ATTR0 + 4, 1),
          ("i.post", "", CG_ATTR0 + 5, 1)],
         [va[1][j] + (va[2][j] + va[3][j] + va[4][j] if j < 3 else 0.0) + va[5][j] for j in range(4)]),

        ("vp_gap_attr2",
         "struct I { float4 p : POSITION; float4 x : ATTR2; float3x3 m; float4 y; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = i.x + float4(i.m[0] + i.m[1] + i.m[2], 0.0) + i.y; }",
         [("i.p", "POSITION", CG_ATTR0 + 0, 1), ("i.x", "ATTR2", CG_ATTR0 + 2, 1),
          ("i.m", "", CG_ATTR0 + 3, 1), ("i.m[0]", "", CG_ATTR0 + 3, 1),
          ("i.m[1]", "", CG_ATTR0 + 4, 1), ("i.m[2]", "", CG_ATTR0 + 5, 1),
          ("i.y", "", CG_ATTR0 + 1, 1)],
         [va[2][j] + (va[3][j] + va[4][j] + va[5][j] if j < 3 else 0.0) + va[1][j] for j in range(4)]),

        ("vp_half_row_3x3",
         "struct I { float4 p : POSITION; half3x3 m : TEXCOORD1; }; "
         "void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = float4(i.m[0] + i.m[1] + i.m[2], 1.0); }",
         None, [va[9][j] + va[10][j] + va[11][j] for j in range(3)] + [1.0]),

        ("vp_bare_param_3x3",
         "void main(float4 p : POSITION, float3x3 m : TEXCOORD1, out float4 op : POSITION, out float4 c : COLOR0) { op = p; c = float4(m[0] + m[1] + m[2], 1.0); }",
         [("p", "POSITION", CG_ATTR0 + 0, 1),
          ("m", "TEXCOORD1", CG_ATTR0 + 9, 1), ("m[0]", "TEXCOORD1", CG_ATTR0 + 9, 1),
          ("m[1]", "TEXCOORD1", CG_ATTR0 + 10, 1), ("m[2]", "TEXCOORD1", CG_ATTR0 + 11, 1)],
         [va[9][j] + va[10][j] + va[11][j] for j in range(3)] + [1.0]),
    ]

    refusal_cases = [
        ("fp_overflow_tc7_4x4", "sce_fp_rsx",
         "struct I { float4x4 m : TEXCOORD7; }; float4 main(I i) : COLOR { return i.m[0]; }",
         "C5102"),
        ("fp_overflow_col0_3x3", "sce_fp_rsx",
         "struct I { float3x3 m : COLOR0; }; float4 main(I i) : COLOR { return float4(i.m[0], 1.0); }",
         "C5102"),
        ("vp_overflow_tc6_4x4", "sce_vp_rsx",
         "struct I { float4 p : POSITION; float4x4 m : TEXCOORD6; }; void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = i.m[0]; }",
         "C5102"),
        ("vp_overflow_attr13_4x4", "sce_vp_rsx",
         "struct I { float4 p : POSITION; float4x4 m : ATTR13; }; void main(I i, out float4 op : POSITION, out float4 c : COLOR0) { op = i.p; c = i.m[0]; }",
         "C5102"),
        ("fp_runtime_row_idx", "sce_fp_rsx",
         "struct I { float4x4 m : TEXCOORD1; float k : TEXCOORD0; }; float4 main(I i) : COLOR { return i.m[int(i.k)]; }",
         "varying-matrix-row-index"),
    ]

    fails = []
    with tempfile.TemporaryDirectory(prefix="mat_in_chk_") as td:
        work = Path(td)
        for name, src, want_recs, want_val in fp_cases:
            rc, msg, blob = compile_cg(compiler, work, name, "sce_fp_rsx", src)
            if rc != 0 or not blob:
                fails.append(f"{name}: compile failed rc={rc}: {msg.strip()}")
                continue
            if want_recs is not None:
                got_recs = [(nm, sm, pr, pref) for (nm, sm, pr, _pt, pref) in input_records(blob)]
                if got_recs != want_recs:
                    fails.append(f"{name}: records got={got_recs} want={want_recs}")
                    continue
            got_val = fp_eval.evaluate(blob, ft, zero_temps=True)
            if not close4(got_val, want_val):
                fails.append(f"{name}: value got={got_val} want={want_val}")

        for name, src, want_recs, want_val in vp_cases:
            rc, msg, blob = compile_cg(compiler, work, name, "sce_vp_rsx", src)
            if rc != 0 or not blob:
                fails.append(f"{name}: compile failed rc={rc}: {msg.strip()}")
                continue
            if want_recs is not None:
                got_recs = [(nm, sm, pr, pref) for (nm, sm, pr, _pt, pref) in input_records(blob)]
                if got_recs != want_recs:
                    fails.append(f"{name}: records got={got_recs} want={want_recs}")
                    continue
            got_val = evaluate_vp(blob, {}, inputs=va, binary32=True, predication=True, branches=True).get(1)
            if not close4(got_val, want_val):
                fails.append(f"{name}: value got={got_val} want={want_val}")

        assert refusal_status(1, "ctrl") is None
        assert "timed out" in refusal_status(124, "ctrl")
        assert "signal" in refusal_status(134, "ctrl")
        assert "signal" in refusal_status(-6, "ctrl")
        assert "expected refusal exit status 1" in refusal_status(0, "ctrl")
        assert "expected refusal exit status 1" in refusal_status(2, "ctrl")

        for name, prof, src, want_err in refusal_cases:
            rc, msg, blob = compile_cg(compiler, work, name, prof, src)
            err = refusal_status(rc, name)
            if err is not None:
                fails.append(f"{err}; msg={msg.strip()[:120]}")
            elif blob is not None or want_err not in msg:
                fails.append(f"{name}: expected refusal '{want_err}' with no output, got blob={blob is not None} msg={msg.strip()[:120]}")

    if fails:
        for f in fails:
            print("FAIL:", f, file=sys.stderr)
        return 1
    print(f"PASS: varying-matrix-input ({len(fp_cases)} FP, {len(vp_cases)} VP, {len(refusal_cases)} refusals)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
