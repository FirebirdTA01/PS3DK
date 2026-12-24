#!/usr/bin/env python3
"""Value checks for smoothstep, distance, and faceforward in vertex shaders."""
import math
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import vp_pow_vector_check as vp_eval

INPUTS = [
    ([-1.5, 0.25, 2.75, -0.5], [0.5, -2.0, 1.25, 3.0], [1.0, 0.5, -1.5, 2.0]),
    ([0.0, 0.5, 1.0, 1.5], [1.0, 1.5, 2.0, 2.5], [0.5, 0.25, 2.5, -0.5]),
    ([2.0, -1.0, 0.5, -3.0], [-0.5, 0.25, -2.0, 1.0], [0.0, 0.0, 0.0, 0.0]),
]


def smoothstep_s(e0, e1, x):
    t = max(0.0, min(1.0, (x - e0) / (e1 - e0)))
    return t * t * (3.0 - 2.0 * t)


def distance_v(a, b):
    return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))


def faceforward_v(n, i, ng):
    d = sum(x * y for x, y in zip(i, ng))
    return list(n) if d < 0.0 else [-x for x in n]


def cases():
    return [
        # smoothstep: scalar, vec2, vec3, vec4, scalar edges + vec x, inverted edges
        (
            "vp_smoothstep_scalar",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : POSITION {\n"
            "    return float4(smoothstep(-1.0, 2.0, a.x), smoothstep(0.0, 1.0, c.y), smoothstep(2.0, -1.0, b.z), 1.0);\n"
            "}\n",
            lambda a, b, c: [smoothstep_s(-1.0, 2.0, a[0]), smoothstep_s(0.0, 1.0, c[1]), smoothstep_s(2.0, -1.0, b[2]), 1.0],
        ),
        (
            "vp_smoothstep_vec2_vec3",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : POSITION {\n"
            "    float2 s2 = smoothstep(a.xy, a.xy + float2(2.0, 3.0), c.xy);\n"
            "    float3 s3 = smoothstep(-1.0, 2.0, b.xyz);\n"
            "    return float4(s2.x, s2.y, s3.y, s3.z);\n"
            "}\n",
            lambda a, b, c: [
                smoothstep_s(a[0], a[0] + 2.0, c[0]),
                smoothstep_s(a[1], a[1] + 3.0, c[1]),
                smoothstep_s(-1.0, 2.0, b[1]),
                smoothstep_s(-1.0, 2.0, b[2]),
            ],
        ),
        (
            "vp_smoothstep_vec4_runtime_edges",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : POSITION {\n"
            "    float4 lo = a - float4(1.0, 2.0, 0.5, 1.5);\n"
            "    float4 hi = a + float4(2.0, 1.0, 2.5, 0.5);\n"
            "    return smoothstep(lo, hi, c);\n"
            "}\n",
            lambda a, b, c: [
                smoothstep_s(a[i] - d0, a[i] + d1, c[i])
                for i, (d0, d1) in enumerate([(1.0, 2.0), (2.0, 1.0), (0.5, 2.5), (1.5, 0.5)])
            ],
        ),
        # distance: scalar, vec2, vec3, vec4, swizzled inputs
        (
            "vp_distance_scalar_vec2_vec3_vec4",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : POSITION {\n"
            "    return float4(distance(a.x, b.x), distance(a.xy, b.zw), distance(a.yzw, b.xzy), distance(a, b));\n"
            "}\n",
            lambda a, b, c: [
                abs(a[0] - b[0]),
                distance_v([a[0], a[1]], [b[2], b[3]]),
                distance_v([a[1], a[2], a[3]], [b[0], b[2], b[1]]),
                distance_v(a, b),
            ],
        ),
        (
            "vp_distance_zero",
            "float4 main(float4 a : TEXCOORD0) : POSITION {\n"
            "    return float4(distance(a.x, a.x), distance(a.xy, a.xy), distance(a.xyz, a.xyz), distance(a, a));\n"
            "}\n",
            lambda a, b, c: [0.0, 0.0, 0.0, 0.0],
        ),
        # faceforward: scalar, vec2, vec3, vec4, zero dot -> -N, negated N, swizzled operands
        (
            "vp_faceforward_scalar_vec2",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : POSITION {\n"
            "    float f1 = faceforward(a.x, b.x, c.x);\n"
            "    float2 f2 = faceforward(a.yz, b.wx, c.zy);\n"
            "    float fz = faceforward(a.w, b.x, 0.0);\n"
            "    return float4(f1, f2.x, f2.y, fz);\n"
            "}\n",
            lambda a, b, c: [
                faceforward_v([a[0]], [b[0]], [c[0]])[0],
                *faceforward_v([a[1], a[2]], [b[3], b[0]], [c[2], c[1]]),
                -a[3],
            ],
        ),
        (
            "vp_faceforward_vec3_swizzled",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : POSITION {\n"
            "    float3 f3 = faceforward(-a.xyz, b.yzw, c.zxy);\n"
            "    return float4(f3, 1.0);\n"
            "}\n",
            lambda a, b, c: [
                *faceforward_v([-a[0], -a[1], -a[2]], [b[1], b[2], b[3]], [c[2], c[0], c[1]]),
                1.0,
            ],
        ),
        (
            "vp_faceforward_vec4",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : POSITION {\n"
            "    return faceforward(a, b, c);\n"
            "}\n",
            lambda a, b, c: faceforward_v(a, b, c),
        ),
    ]


def close4(got, want, tol=1e-3):
    return len(got) == 4 and all(math.isfinite(x) and abs(x - y) <= tol * max(1.0, abs(y)) for x, y in zip(got, want))


def main():
    if len(sys.argv) != 2:
        print("usage: vp_geometric_builtins_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = sys.argv[1]
    vp_eval.predication_selftest()

    passed = 0
    failed = 0
    with tempfile.TemporaryDirectory(prefix="vp_geom_") as td:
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
            for a_vec, b_vec, c_vec in INPUTS:
                got = vp_eval.evaluate(
                    blob, {},
                    inputs={8: list(a_vec), 9: list(b_vec), 10: list(c_vec)},
                    binary32=True, predication=True,
                ).get(0)
                want = expected_fn(a_vec, b_vec, c_vec)
                if not got or not close4(got, want):
                    print(f"FAIL {name}: a={a_vec} b={b_vec} c={c_vec} got={got} want={want}", file=sys.stderr)
                    ok = False
                    break
            if ok:
                passed += 1
                print(f"PASS: {name}")
            else:
                failed += 1

    print(f"vp_geometric_builtins_check: {passed}/{passed + failed} passed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
