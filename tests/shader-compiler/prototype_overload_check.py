#!/usr/bin/env python3
"""A call through a prototype runs the body with that prototype's parameter types.

Measured on the established compiler for all pairs of ten types, both orders
of the bodies and both stages.  The first body with the same number of
parameters used to run, whatever its types.
"""
import itertools
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

ARGUMENTS = {"float": "a.x", "half": "(half)a.x", "int": "(int)a.x", "float2": "a.xy", "half2": "(half2)a.xy",
             "int2": "(int2)a.xy", "bool2": "(bool2)a.xy", "float3": "a.xyz", "float4": "a", "half4": "(half4)a"}


def evaluate(stage, blob, a):
    if stage == "fp":
        return fp_eval.evaluate(blob, {"TEX0": list(a)})
    return vp_eval.evaluate(blob, {}, inputs={8: list(a)}, binary32=True, predication=True).get(0)


def cases():
    for first, second in itertools.permutations(ARGUMENTS, 2):
        bodies = [f"float f({first} v) {{ return 1; }}", f"float f({second} v) {{ return 2; }}"]
        for order in (bodies, bodies[::-1]):
            yield (f"{first} {second} {'swapped' if order != bodies else 'in order'}",
                   f"float f({first} v); float f({second} v);\n"
                   f"float2 g(float4 a) {{ return float2(f({ARGUMENTS[first]}), f({ARGUMENTS[second]})); }}\n" + "\n".join(order),
                   "float4(g(a), 0, 1)", [1, 2, 0, 1])
    # Only one of the two has a prototype before the call; it takes the scalar.
    yield ("one prototype", "float2 f(float v);\nfloat2 g(float x) { return f(x); }\nfloat2 f(float2 v) { return v; }\n"
           "float2 f(float v) { return float2(v, 17); }", "float4(g(a.x), g(a.y))", [1.5, 17, -1.75, 17])
    yield ("array sizes", "float f(float v[2]); float f(float v[3]);\n"
           "float g(float4 a) { float p[3]; p[0] = a.x; p[1] = a.y; p[2] = a.z; return f(p); }\n"
           "float f(float v[2]) { return v[0]; }\nfloat f(float v[3]) { return v[2]; }", "float4(g(a), 0, 0, 1)", [3, 0, 0, 1])


def main():
    if len(sys.argv) != 2:
        print("usage: prototype_overload_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="prototype_overload_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for stage in ("fp", "vp"):
            for name, functions, result, want in cases():
                cg.write_text(f"{functions}\nfloat4 main(float4 a : TEXCOORD0) : {'COLOR' if stage == 'fp' else 'POSITION'} "
                              f"{{ return {result}; }}\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30)
                got = evaluate(stage, out.read_bytes(), [1.5, -1.75, 3.0, 2.0]) if r.returncode == 0 and out.is_file() else None
                if got and None not in got and all(abs(g - w) <= 1e-3 for g, w in zip(got, want)):
                    passed += 1
                else:
                    failed += 1
                    print(f"FAIL {stage} {name}: got={got} want={want} rc={r.returncode} {r.stderr.strip()[:160]}", file=sys.stderr)
    print(f"prototype-overload: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
