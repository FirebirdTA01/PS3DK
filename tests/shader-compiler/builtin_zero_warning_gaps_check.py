#!/usr/bin/env python3
"""Value and container checks for zero-warning built-in overload and width gaps (C4..C8).

Covers:
  - C4: scalar normalize(float) and refract(float, float, float) (FP + VP); refract of
    three half scalars takes the half3 version, as the established compiler does
  - C5: FP refract widths 1, 2, 4
  - C6: determinant on non-float inputs (half/fixed/int scalar/vector, half/fixed matrix)
  - C7: texRECT(samplerRECT, float3/half3) shadow-compare overloads
  - C8: a scalar coordinate of tex2D, texRECT and tex2Dproj repeats in every lane
"""
import math
import pathlib
import struct
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import fp_sources
import vp_pow_vector_check as vp_eval

INPUTS = [
    ([-1.5, 0.25, 2.0, -0.5], [0.5, -0.5, 0.25, 1.0], [0.5, -0.5, 1.25, 0.0]),
    ([0.0, 2.0, -1.0, 0.75], [0.25, 0.75, -0.5, 0.5], [2.0, 0.25, -1.0, 0.5]),
    ([1.0, 0.0, -0.5, 0.25], [0.0, 1.0, 0.0, -0.5], [0.5, 0.75, 0.5, 1.0]),
]


def sign_s(x):
    return 1.0 if x > 0.0 else (-1.0 if x < 0.0 else 0.0)


def refract_v(i, n, eta):
    d = sum(a * b for a, b in zip(i, n))
    k = 1.0 - eta * eta * (1.0 - d * d)
    if k <= 0.0:
        return [0.0] * len(i)
    c = eta * d + math.sqrt(k)
    return [eta * a - c * b for a, b in zip(i, n)]


def value_cases():
    return [
        # C4: scalar normalize (FP + VP)
        (
            "normalize_scalar",
            ("fp", "vp"),
            "float4 main(float4 a : TEXCOORD0) : {OUT} {\n"
            "    return float4(normalize(a.x), normalize(a.y), normalize(a.z), normalize(a.w));\n"
            "}\n",
            lambda a, b, c: [sign_s(x) for x in a],
        ),
        # C4 + C5a: VP refract widths 1, 2, 4 evaluated by value (FP widths 1, 2, 4
        # use DIVSQR 0x3b, verified in fp_refract_shape_cases below).
        (
            "refract_scalar_and_vec2",
            ("vp",),
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : {OUT} {\n"
            "    float r1 = refract(a.x, b.x, c.x);\n"
            "    float2 r2 = refract(a.xy, b.xy, c.x);\n"
            "    return float4(r1, r2.x, r2.y, 1.0);\n"
            "}\n",
            lambda a, b, c: [
                refract_v([a[0]], [b[0]], c[0])[0],
                *refract_v([a[0], a[1]], [b[0], b[1]], c[0]),
                1.0,
            ],
        ),
        (
            "refract_vec4",
            ("vp",),
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : {OUT} {\n"
            "    return refract(a, b, c.x);\n"
            "}\n",
            lambda a, b, c: refract_v(a, b, c[0]),
        ),
        # The established compiler gives three lanes here, not one.
        (
            "refract_half_scalars",
            ("vp",),
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : {OUT} {\n"
            "    return float4(refract((half)a.x, (half)b.x, (half)c.x), 1.0);\n"
            "}\n",
            lambda a, b, c: refract_v([a[0]] * 3, [b[0]] * 3, c[0]) + [1.0],
        ),
        # C6: determinant on non-float types
        (
            "determinant_fixed_and_int",
            ("fp", "vp"),
            "float4 main(float4 a : TEXCOORD0) : {OUT} {\n"
            "    fixed f1 = fixed(a.y);\n"
            "    fixed2 fv = fixed2(a.xy);\n"
            "    int iv = int(a.z);\n"
            "    int3 iv3 = int3(a.xyz);\n"
            "    return float4(determinant(f1), determinant(fv), determinant(iv), determinant(iv3));\n"
            "}\n",
            lambda a, b, c: [
                a[1],
                a[0],
                float(math.trunc(a[2])),
                float(math.trunc(a[0])),
            ],
        ),
        (
            "determinant_half_fp",
            ("fp",),
            "float4 main(float4 a : TEXCOORD0) : {OUT} {\n"
            "    half2x2 hm = half2x2(a.x, a.y, a.z, a.w);\n"
            "    half2 hv = half2(a.xy);\n"
            "    half hs = half(a.w);\n"
            "    return float4(determinant(hm), determinant(hv), determinant(hs), 1.0);\n"
            "}\n",
            lambda a, b, c: [a[0] * a[3] - a[1] * a[2], a[0], a[3], 1.0],
        ),
    ]


def fp_refract_shape_cases():
    # FP refract emits DIVSQR (0x3b), which fp_eval keeps unmodelled; verify
    # each newly lowered width uses the matching dot opcode and emits DIVSQR.
    return [
        (
            "refract_scalar_fp_shape",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : COLOR {\n"
            "    return float4(refract(a.x, b.x, c.x), 0.0, 0.0, 1.0);\n"
            "}\n",
            0x02,  # MUL (no DP3)
        ),
        (
            "refract_vec2_fp_shape",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : COLOR {\n"
            "    return float4(refract(a.xy, b.xy, c.x), 0.0, 1.0);\n"
            "}\n",
            0x38,  # DP2
        ),
        (
            "refract_vec4_fp_shape",
            "float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, float4 c : TEXCOORD2) : COLOR {\n"
            "    return refract(a, b, c.x);\n"
            "}\n",
            0x06,  # DP4
        ),
    ]


def fp_refract_scalar_rows():
    # Three half or fixed scalars take the three-lane version: the same
    # operations as the spelled-out vectors (the values are judged in the VP).
    for kind in ("half", "fixed"):
        text = "float4 main(float4 t : TEXCOORD0) : COLOR { %s3 v = (%s3)t.xyz; return float4(refract(%%s), 1.0); }\n" % (kind, kind)
        yield f"refract_{kind}_scalars", text % "v.x, v.y, v.z", text % "v.xxx, v.yyy, v.z"


def compile_only_cases():
    return [
        # C7: texRECT with float3 / half3 shadow-compare coord (FP)
        (
            "texRECT_float3_fp",
            "sce_fp_rsx",
            "float4 main(uniform samplerRECT s : TEXUNIT0, float3 t : TEXCOORD0) : COLOR {\n"
            "    return texRECT(s, t);\n"
            "}\n",
        ),
        (
            "texRECT_half3_fp",
            "sce_fp_rsx",
            "float4 main(uniform samplerRECT s : TEXUNIT0, half3 t : TEXCOORD0) : COLOR {\n"
            "    return texRECT(s, t);\n"
            "}\n",
        ),
        # C8: scalar coord on tex2D (FP + VP) and tex2Dproj (FP)
        (
            "tex2D_scalar_fp",
            "sce_fp_rsx",
            "float4 main(uniform sampler2D s : TEXUNIT0, float t : TEXCOORD0) : COLOR {\n"
            "    return tex2D(s, t);\n"
            "}\n",
        ),
        (
            "tex2D_scalar_half_fp",
            "sce_fp_rsx",
            "float4 main(uniform sampler2D s : TEXUNIT0, half t : TEXCOORD0) : COLOR {\n"
            "    return tex2D(s, t);\n"
            "}\n",
        ),
        (
            "tex2D_scalar_vp",
            "sce_vp_rsx",
            "float4 main(uniform sampler2D s : TEXUNIT0, float t : TEXCOORD0) : POSITION {\n"
            "    return tex2D(s, t);\n"
            "}\n",
        ),
        (
            "tex2Dproj_scalar_fp",
            "sce_fp_rsx",
            "float4 main(uniform sampler2D s : TEXUNIT0, float t : TEXCOORD0) : COLOR {\n"
            "    return tex2Dproj(s, t);\n"
            "}\n",
        ),
    ]


def twin_cases():
    # A scalar in place of a vector gives the microcode of the swizzle that
    # repeats it (measured on the established compiler for every row).
    rows = []
    for fn, sampler in (("tex2D", "sampler2D"), ("texRECT", "samplerRECT")):
        for prefix in ("", "f1", "f3", "f4", "h1", "h4"):
            fill = ", 1.0" if prefix.endswith("3") else ""
            for kind in ("float", "half"):
                rows.append((prefix + fn, sampler, "float4(%s%s)" if fill else "%s%s", fill, kind, "xx"))
    rows += [("tex2Dproj", "sampler2D", "%s%s", "", kind, "xxx") for kind in ("float", "half")]
    for fn, sampler, form, fill, kind, lanes in rows:
        for label, value in (("input", "t.x"), ("computed", "t.x * t.y + t.z")):
            text = ("uniform %s s : TEXUNIT0; float4 main(float4 t : TEXCOORD0) : COLOR { %s u = %s; return %s; }\n"
                    % (sampler, kind, value, form))
            yield ("%s_%s_%s" % (fn, kind, label),
                   text % ("%s(s, u)" % fn, fill), text % ("%s(s, u.%s)" % (fn, lanes), fill))


def microcode(blob):
    size, offset = struct.unpack_from(">2I", blob, 24)
    return blob[offset:offset + size]


def refusal_cases():
    return [
        (
            "determinant_bool_refused",
            "sce_fp_rsx",
            "float4 main(float4 a : TEXCOORD0) : COLOR {\n"
            "    bool b = a.x > 0.0;\n"
            "    return float4(determinant(b), 0, 0, 1);\n"
            "}\n",
        ),
    ]


def refusal_status(rc, label):
    if rc == 124:
        raise AssertionError(f"{label}: compiler timed out; a timeout is not a refusal")
    if rc < 0 or rc >= 128:
        raise AssertionError(f"{label}: compiler crashed with status {rc}; a crash is not a refusal")
    if rc != 1:
        raise AssertionError(f"{label}: expected exit 1 refusal, got {rc}")


def close4(got, want, tol=1e-2):
    return len(got) == 4 and all(math.isfinite(x) and abs(x - y) <= tol * max(1.0, abs(y)) for x, y in zip(got, want))


def main():
    if len(sys.argv) != 2:
        print("usage: builtin_zero_warning_gaps_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = sys.argv[1]
    assert fp_eval.self_test()
    vp_eval.predication_selftest()

    passed = 0
    failed = 0
    with tempfile.TemporaryDirectory(prefix="builtin_gaps_") as td:
        tdp = pathlib.Path(td)

        for name, stages, template, expected_fn in value_cases():
            for st in stages:
                prof = "sce_fp_rsx" if st == "fp" else "sce_vp_rsx"
                out_sem = "COLOR" if st == "fp" else "POSITION"
                src = template.replace("{OUT}", out_sem)
                cg = tdp / f"{name}_{st}.cg"
                outp = tdp / f"{name}_{st}.bin"
                cg.write_text(src, encoding="ascii")
                r = subprocess.run(
                    [compiler, "-p", prof, "-O1", "--emit-container", str(outp), str(cg)],
                    capture_output=True, text=True, timeout=30,
                )
                if r.returncode != 0 or not outp.is_file():
                    print(f"FAIL {name}_{st}: rc={r.returncode} err={r.stderr.strip()}", file=sys.stderr)
                    failed += 1
                    continue
                blob = outp.read_bytes()
                ok = True
                for a, b, c in INPUTS:
                    if st == "fp":
                        got = fp_eval.evaluate(blob, {"TEX0": list(a), "TEX1": list(b), "TEX2": list(c)})
                    else:
                        got = vp_eval.evaluate(
                            blob, {},
                            inputs={8: list(a), 9: list(b), 10: list(c)},
                            binary32=True, predication=True,
                        ).get(0)
                    want = expected_fn(a, b, c)
                    if not got or not close4(got, want):
                        print(f"FAIL {name}_{st}: a={a} b={b} c={c} got={got} want={want}", file=sys.stderr)
                        ok = False
                        break
                if ok:
                    passed += 1
                    print(f"PASS: {name}_{st}")
                else:
                    failed += 1

        for name, src, expected_dot_op in fp_refract_shape_cases():
            cg = tdp / f"{name}.cg"
            outp = tdp / f"{name}.bin"
            cg.write_text(src, encoding="ascii")
            r = subprocess.run(
                [compiler, "-p", "sce_fp_rsx", "-O1", "--emit-container", str(outp), str(cg)],
                capture_output=True, text=True, timeout=30,
            )
            if r.returncode != 0 or not outp.is_file():
                print(f"FAIL {name}: rc={r.returncode} err={r.stderr.strip()}", file=sys.stderr)
                failed += 1
                continue
            ops = [((w[0] >> 24) & 0x3F) for w, _ in fp_sources.instructions(fp_sources.ucode_words(outp.read_bytes()))]
            if expected_dot_op in ops and 0x3B in ops and 0x05 not in ops:
                passed += 1
                print(f"PASS: {name}")
            else:
                print(f"FAIL {name}: ops={[hex(o) for o in ops]} expected {hex(expected_dot_op)} + 0x3b without DP3(0x5)", file=sys.stderr)
                failed += 1

        for name, prof, src in compile_only_cases():
            cg = tdp / f"{name}.cg"
            outp = tdp / f"{name}.bin"
            cg.write_text(src, encoding="ascii")
            r = subprocess.run(
                [compiler, "-p", prof, "-O1", "--emit-container", str(outp), str(cg)],
                capture_output=True, text=True, timeout=30,
            )
            if r.returncode == 0 and outp.is_file() and outp.stat().st_size > 0:
                passed += 1
                print(f"PASS: {name}")
            else:
                print(f"FAIL {name}: rc={r.returncode} err={r.stderr.strip()}", file=sys.stderr)
                failed += 1

        for name, scalar, spelled in fp_refract_scalar_rows():
            shapes = []
            for form, src in (("scalar", scalar), ("spelled", spelled)):
                cg, outp = tdp / f"{name}_{form}.cg", tdp / f"{name}_{form}.bin"
                cg.write_text(src, encoding="ascii")
                r = subprocess.run([compiler, "-p", "sce_fp_rsx", "-O1", "--emit-container", str(outp), str(cg)],
                                   capture_output=True, text=True, timeout=30)
                shapes.append(sorted((w[0] >> 24) & 0x3F for w, _ in fp_sources.instructions(
                    fp_sources.ucode_words(outp.read_bytes()))) if r.returncode == 0 and outp.is_file() else r.stderr.strip())
            if shapes[0] == shapes[1] and 0x05 in shapes[0] and 0x3B in shapes[0]:
                passed += 1
                print(f"PASS: {name}_fp_shape")
            else:
                print(f"FAIL {name}_fp_shape: {shapes}", file=sys.stderr)
                failed += 1

        for name, scalar, spelled in twin_cases():
            codes = []
            for form, src in (("scalar", scalar), ("spelled", spelled)):
                cg, outp = tdp / f"{name}_{form}.cg", tdp / f"{name}_{form}.bin"
                cg.write_text(src, encoding="ascii")
                r = subprocess.run([compiler, "-p", "sce_fp_rsx", "-O1", "--emit-container", str(outp), str(cg)],
                                   capture_output=True, text=True, timeout=30)
                codes.append(microcode(outp.read_bytes()) if r.returncode == 0 and outp.is_file() else r.stderr.strip())
            if isinstance(codes[0], bytes) and codes[0] == codes[1]:
                passed += 1
                print(f"PASS: {name}")
            else:
                print(f"FAIL {name}: the scalar form differs from its swizzle: {codes}", file=sys.stderr)
                failed += 1

        for name, prof, src in refusal_cases():
            cg = tdp / f"{name}.cg"
            outp = tdp / f"{name}.bin"
            cg.write_text(src, encoding="ascii")
            r = subprocess.run(
                [compiler, "-p", prof, "-O1", "--emit-container", str(outp), str(cg)],
                capture_output=True, text=True, timeout=30,
            )
            try:
                refusal_status(r.returncode, name)
                if outp.exists():
                    raise AssertionError(f"{name}: refused compile left container behind")
                passed += 1
                print(f"PASS: {name} (refused)")
            except AssertionError as exc:
                print(f"FAIL {exc}", file=sys.stderr)
                failed += 1

    print(f"builtin_zero_warning_gaps_check: {passed}/{passed + failed} passed")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
