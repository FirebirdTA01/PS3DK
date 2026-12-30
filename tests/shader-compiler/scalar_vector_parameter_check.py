#!/usr/bin/env python3
"""A scalar argument or default fills every lane of a vector parameter.

Measured on the established compiler in both stages.  dot(x, x) of a float2 x
that was given a scalar summed three lanes, and return x was refused.
"""
import os
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

# (parameter type, lanes, conversion of the scalar)
TYPES = [("float2", 2, float), ("float3", 3, float), ("float4", 4, float), ("half2", 2, float),
         ("half4", 4, float), ("int2", 2, lambda v: float(int(v))), ("int3", 3, lambda v: float(int(v))),
         ("bool2", 2, lambda v: float(v != 0)), ("bool4", 4, lambda v: float(v != 0))]
# (name, source, value from a, may be a default)
SCALARS = [("literal", "1.75", lambda a: 1.75, True), ("int literal", "2", lambda a: 2.0, True),
           ("input", "a.x", lambda a: a[0], False), ("expression", "(a.x + a.y)", lambda a: a[0] + a[1], False),
           ("half", "((half)a.y)", lambda a: a[1], False), ("int", "((int)a.x)", lambda a: float(int(a[0])), False)]
# (name, return type, body, result from the converted value and the lane count)
BODIES = [
    ("return", "float4", "{t} y = x; return float4(y.x, y.{last}, {n}, 1);", lambda v, n: [v, v, n, 1]),
    ("returned", "{t}", "return x;", None),
    ("dot", "float4", "return float4(dot((float{n})x, (float{n})x), 0, 0, 1);", lambda v, n: [n * v * v, 0, 0, 1]),
    ("weighted", "float4", "return float4(dot((float{n})x, float4(1, 2, 4, 8).{lanes}), 0, 0, 1);",
     lambda v, n: [v * (2 ** n - 1), 0, 0, 1]),
    ("nested", "float4", "return float4(inner(x), 0, 1);", lambda v, n: [v, v, 0, 1]),
    ("one lane written", "float4", "x.y = 0; return float4(x.x, x.y, x.{last}, 1);",
     lambda v, n: [v, 0, 0 if n == 2 else v, 1]),
]
VECTORS = [[1.5, -2.25, 0.5, 1.0], [-3.0, 1.0, 0.0, 2.0], [0.0, 0.0, 1.0, 1.0]]


def evaluate(stage, blob, a):
    if stage == "fp":
        return fp_eval.evaluate(blob, {"TEX0": list(a)})
    return vp_eval.evaluate(blob, {}, inputs={8: list(a)}, binary32=True, predication=True).get(0)


def main():
    if len(sys.argv) != 2:
        print("usage: scalar_vector_parameter_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # Keep the loads of 0 that the compiler leaves out because an unwritten
    # register reads as 0: the evaluator refuses every unwritten lane.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="scalar_vector_parameter_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for stage in ("fp", "vp"):
            for vtype, n, convert in TYPES:
                for bname, result, body, value in BODIES:
                    for sname, scalar, given, constant in SCALARS:
                        for default in ((False, True) if constant else (False,)):
                            fill = {"t": vtype, "n": n, "last": "xyzw"[n - 1], "lanes": "xyzw"[:n]}
                            call = "f()" if default else f"f({scalar})"
                            if bname == "returned":
                                call = {2: f"float4({call}, 0, 1)", 3: f"float4({call}, 1)", 4: f"float4({call})"}[n]
                            cg.write_text(
                                f"float2 inner({vtype} x) {{ return float2(x.x, x.{fill['last']}); }}\n"
                                f"{result.format(**fill)} f({vtype} x{' = ' + scalar if default else ''}) {{ {body.format(**fill)} }}\n"
                                f"float4 main(float4 a : TEXCOORD0) : {'COLOR' if stage == 'fp' else 'POSITION'} {{ return {call}; }}\n",
                                encoding="ascii")
                            out.unlink(missing_ok=True)
                            r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                               capture_output=True, text=True, timeout=30, env=env)
                            problem = None
                            if r.returncode or not out.is_file():
                                problem = f"rc={r.returncode} {r.stderr.strip()[:200]}"
                            for a in VECTORS if problem is None else ():
                                v = convert(given(a))
                                want = value(v, n) if value else ([v] * n + [0, 0, 0, 1][n:])
                                try:
                                    got = evaluate(stage, out.read_bytes(), a)
                                except (fp_eval.Unmodelled, fp_eval.UndefinedValue) as exc:
                                    problem = f"{type(exc).__name__}: {exc}"
                                    break
                                if not got or None in got or not all(abs(g - w) <= 2e-3 * max(1, abs(w)) for g, w in zip(got, want)):
                                    problem = f"a={a} got={got} want={want}"
                                    break
                            if problem:
                                failed += 1
                                print(f"FAIL {stage} {vtype} {bname} {sname}{' default' if default else ''}: {problem}", file=sys.stderr)
                            else:
                                passed += 1
    print(f"scalar-vector-parameter: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
