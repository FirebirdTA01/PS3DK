#!/usr/bin/env python3
"""Value checks for atan and atan2 in vertex shaders across widths 1..4 and all quadrants."""
import math
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import vp_pow_vector_check as vp_eval

INPUTS = [
    ([0.0, 0.5, 1.0, 3.5], [2.0, 1.5, 1.0, 0.25]),
    ([-0.5, -1.0, -4.0, 0.25], [-1.5, -1.0, 0.5, -2.0]),
    ([2.0, -2.0, 0.0, 0.0], [0.0, 0.0, 3.0, -3.0]),
]


def cases():
    return [
        (
            "vp_atan_scalar_and_vec",
            "float4 main(float4 a : TEXCOORD0) : POSITION {\n"
            "    float s = atan(a.x);\n"
            "    float3 v = atan(a.yzw);\n"
            "    return float4(s, v.x, v.y, v.z);\n"
            "}\n",
            lambda a, b: [math.atan(x) for x in a],
        ),
        (
            "vp_atan_vec2_swizzled",
            "float4 main(float4 a : TEXCOORD0) : POSITION {\n"
            "    float2 v = atan(a.wz);\n"
            "    float2 u = atan(-a.yx);\n"
            "    return float4(v.x, v.y, u.x, u.y);\n"
            "}\n",
            lambda a, b: [math.atan(a[3]), math.atan(a[2]), math.atan(-a[1]), math.atan(-a[0])],
        ),
        (
            "vp_atan_vec4",
            "float4 main(float4 a : TEXCOORD0) : POSITION {\n"
            "    return atan(a);\n"
            "}\n",
            lambda a, b: [math.atan(x) for x in a],
        ),
        (
            "vp_atan2_scalar",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : POSITION {\n"
            "    return float4(atan2(a.x, b.x), atan2(a.y, b.y), atan2(a.z, b.z), atan2(a.w, b.w));\n"
            "}\n",
            lambda a, b: [math.atan2(y, x) for y, x in zip(a, b)],
        ),
        (
            "vp_atan2_vec2_vec3",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : POSITION {\n"
            "    float2 v2 = atan2(a.xy, b.xy);\n"
            "    float3 v3 = atan2(a.yzw, b.yzw);\n"
            "    return float4(v2.x, v2.y, v3.y, v3.z);\n"
            "}\n",
            lambda a, b: [
                math.atan2(a[0], b[0]),
                math.atan2(a[1], b[1]),
                math.atan2(a[2], b[2]),
                math.atan2(a[3], b[3]),
            ],
        ),
        (
            "vp_atan2_vec4_all_quadrants",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : POSITION {\n"
            "    return atan2(a, b);\n"
            "}\n",
            lambda a, b: [math.atan2(y, x) for y, x in zip(a, b)],
        ),
        (
            "vp_atan2_mixed_scalar_vec",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : POSITION {\n"
            "    float3 v = atan2(a.xyz, b.x);\n"
            "    return float4(v, atan2(a.w, b.w));\n"
            "}\n",
            lambda a, b: [
                math.atan2(a[0], b[0]),
                math.atan2(a[1], b[0]),
                math.atan2(a[2], b[0]),
                math.atan2(a[3], b[3]),
            ],
        ),
    ]


def close4(got, want, tol=2e-3):
    return len(got) == 4 and all(math.isfinite(x) and abs(x - y) <= tol for x, y in zip(got, want))


def main():
    if len(sys.argv) != 2:
        print("usage: vp_atan_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = sys.argv[1]
    vp_eval.predication_selftest()

    passed = 0
    failed = 0
    with tempfile.TemporaryDirectory(prefix="vp_atan_") as td:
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
            for a_vec, b_vec in INPUTS:
                # Skip (0, 0) lane pairs for atan2_mixed_scalar_vec if b[0]==0 and a[i]==0
                if name == "vp_atan2_mixed_scalar_vec" and b_vec[0] == 0.0 and any(x == 0.0 for x in a_vec[:3]):
                    continue
                got = vp_eval.evaluate(
                    blob, {},
                    inputs={8: list(a_vec), 9: list(b_vec)},
                    binary32=True, predication=True,
                ).get(0)
                want = expected_fn(a_vec, b_vec)
                if not got or not close4(got, want):
                    print(f"FAIL {name}: a={a_vec} b={b_vec} got={got} want={want}", file=sys.stderr)
                    ok = False
                    break
            if ok:
                passed += 1
                print(f"PASS: {name}")
            else:
                failed += 1

    print(f"vp_atan_check: {passed}/{passed + failed} passed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
