#!/usr/bin/env python3
"""Value checks for float <-> half conversions (ftoh / htof) in vertex shaders.

RSX vertex shaders operate on 32-bit float registers only (no FP16 register
bank).  Explicit and implicit float <-> half casts in vertex programs must
lower as value-preserving FP32 copies rather than refusing with
'half precision is fragment-only', while fragment half casts stay unchanged.
"""
import math
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

INPUTS = [
    ([-1.5, 0.25, 2.75, -0.5], [0.5, -2.0, 1.25, 3.0]),
    ([0.0, -0.125, 4.0, 1.5], [-3.25, 0.0, 0.75, -1.0]),
    ([3.5, 1.0, -4.5, 0.25], [2.0, 1.5, -0.5, 0.5]),
]


def cases():
    return [
        (
            "vp_htof_scalar_mul",
            "float4 main(float4 p : POSITION, half a : TEXCOORD0) : POSITION {\n"
            "    return p * (float)a;\n"
            "}\n",
            lambda p, t: [x * t[0] for x in p],
        ),
        (
            "vp_ftoh_scalar_add",
            "float4 main(float4 p : POSITION, float4 t : TEXCOORD0) : POSITION {\n"
            "    half h = (half)p.x;\n"
            "    half k = (half)t.y;\n"
            "    return float4(h + (half)1.0, k - h, (float)h * 2.0, 1.0);\n"
            "}\n",
            lambda p, t: [p[0] + 1.0, t[1] - p[0], p[0] * 2.0, 1.0],
        ),
        (
            "vp_htof_vec2_vec3_vec4",
            "float4 main(float4 p : POSITION, half4 t : TEXCOORD0) : POSITION {\n"
            "    float2 a = (float2)t.xy;\n"
            "    float3 b = (float3)t.yzw;\n"
            "    float4 c = (float4)t;\n"
            "    return float4(a.x + b.x, a.y + b.y, b.z + c.z, c.w + p.w);\n"
            "}\n",
            lambda p, t: [t[0] + t[1], t[1] + t[2], t[3] + t[2], t[3] + p[3]],
        ),
        (
            "vp_ftoh_vec2_vec3_vec4",
            "float4 main(float4 p : POSITION, float4 t : TEXCOORD0) : POSITION {\n"
            "    half2 a = (half2)p.xy;\n"
            "    half3 b = (half3)t.xyz;\n"
            "    half4 c = (half4)(p + t);\n"
            "    return float4((float)a.x + (float)b.x, (float)a.y + (float)b.y, (float)b.z, (float)c.w);\n"
            "}\n",
            lambda p, t: [p[0] + t[0], p[1] + t[1], t[2], p[3] + t[3]],
        ),
        (
            "vp_roundtrip_helper",
            "half3 mix_half(float3 a, half3 b) {\n"
            "    half3 ha = (half3)a;\n"
            "    return ha * (half)0.5 + b;\n"
            "}\n"
            "float4 main(float4 p : POSITION, float4 t : TEXCOORD0) : POSITION {\n"
            "    half3 r = mix_half(p.xyz, (half3)t.xyz);\n"
            "    return float4((float3)r, p.w);\n"
            "}\n",
            lambda p, t: [p[0] * 0.5 + t[0], p[1] * 0.5 + t[1], p[2] * 0.5 + t[2], p[3]],
        ),
        (
            "vp_half_cast_in_branch",
            "float4 main(float4 p : POSITION, half4 t : TEXCOORD0) : POSITION {\n"
            "    float s;\n"
            "    if (p.x >= 0.0) s = (float)t.x + 1.0;\n"
            "    else s = (float)t.y - 1.0;\n"
            "    return float4(s, (float)t.z, (float)t.w, 1.0);\n"
            "}\n",
            lambda p, t: [(t[0] + 1.0) if p[0] >= 0.0 else (t[1] - 1.0), t[2], t[3], 1.0],
        ),
        (
            "vp_half_cast_struct",
            "struct S { half a; half2 bc; float d; };\n"
            "float4 main(float4 p : POSITION, float4 t : TEXCOORD0) : POSITION {\n"
            "    S s = { (half)t.x, (half2)t.yz, (float)(half)p.w };\n"
            "    return float4((float)s.a, (float2)s.bc, s.d);\n"
            "}\n",
            lambda p, t: [t[0], t[1], t[2], p[3]],
        ),
        (
            "vp_half_cast_implicit_constructor",
            "float4 main(float4 p : POSITION, float4 t : TEXCOORD0) : POSITION {\n"
            "    half3 h = half3(p.x, t.y, p.z + t.z);\n"
            "    float3 f = float3(h);\n"
            "    return float4(f, 1.0);\n"
            "}\n",
            lambda p, t: [p[0], t[1], p[2] + t[2], 1.0],
        ),
    ]


def close4(got, want, tol=1e-4):
    return len(got) == 4 and all(math.isfinite(a) and abs(a - b) <= tol for a, b in zip(got, want))


def main():
    if len(sys.argv) != 2:
        print("usage: vp_half_cast_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = sys.argv[1]
    assert fp_eval.self_test()
    vp_eval.predication_selftest()

    passed = 0
    failed = 0
    with tempfile.TemporaryDirectory(prefix="vp_half_cast_") as td:
        tdp = pathlib.Path(td)
        for name, src, expected_fn in cases():
            cg = tdp / f"{name}.cg"
            vpo = tdp / f"{name}.vpo"
            cg.write_text(src, encoding="ascii")
            r = subprocess.run(
                [compiler, "-p", "sce_vp_rsx", "-O1", "--emit-container", str(vpo), str(cg)],
                capture_output=True, text=True, timeout=30,
            )
            if r.returncode != 0 or not vpo.is_file():
                print(f"FAIL {name}: rc={r.returncode} err={r.stderr.strip()}", file=sys.stderr)
                failed += 1
                continue
            blob = vpo.read_bytes()
            ok = True
            for p_vec, t_vec in INPUTS:
                got = vp_eval.evaluate(blob, {}, inputs={0: list(p_vec), 8: list(t_vec)}, binary32=True, predication=True).get(0)
                want = expected_fn(p_vec, t_vec)
                if not got or not close4(got, want):
                    print(f"FAIL {name}: p={p_vec} t={t_vec} got={got} want={want}", file=sys.stderr)
                    ok = False
                    break
            if ok:
                passed += 1
                print(f"PASS: {name}")
            else:
                failed += 1

        # Fragment regression guard: ftoh/htof still work in FP
        fp_cg = tdp / "fp_half_guard.cg"
        fp_fpo = tdp / "fp_half_guard.fpo"
        fp_cg.write_text(
            "float4 main(float4 t : TEXCOORD0) : COLOR {\n"
            "    half3 h = (half3)t.xyz;\n"
            "    return float4((float3)(h * (half)2.0), 1.0);\n"
            "}\n",
            encoding="ascii",
        )
        r = subprocess.run(
            [compiler, "-p", "sce_fp_rsx", "-O1", "--emit-container", str(fp_fpo), str(fp_cg)],
            capture_output=True, text=True, timeout=30,
        )
        if r.returncode != 0 or not fp_fpo.is_file():
            print(f"FAIL fp_half_guard: rc={r.returncode} err={r.stderr.strip()}", file=sys.stderr)
            failed += 1
        else:
            got = fp_eval.evaluate(fp_fpo.read_bytes(), {"TEX0": [-1.5, 0.25, 2.5, 1.0]})
            want = [-3.0, 0.5, 5.0, 1.0]
            if close4(got, want, tol=1e-2):
                passed += 1
                print("PASS: fp_half_guard")
            else:
                print(f"FAIL fp_half_guard: got={got} want={want}", file=sys.stderr)
                failed += 1

    print(f"vp_half_cast_check: {passed}/{passed + failed} passed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
