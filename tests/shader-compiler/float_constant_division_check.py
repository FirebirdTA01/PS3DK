#!/usr/bin/env python3
"""A float set from a whole number stays a float in constant arithmetic.

`float k = 5; k / 2` was divided as two ints and gave 2.  The values are those
of the established compiler.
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

INPUT = [1.5, -2.25, 3.75, -4.5]
HELPERS = """float g() { return 5; }
float f(float x) { return x / 2; }
half h(half x, int y) { return x / y; }
static const float K = 5;
"""
BOTH = ("fp", "vp")
# (name, body, result, stages)
CASES = [
    ("variable", "float k = 5; return float4(k / 2, 0, 0, 1);", [2.5, 0, 0, 1], BOTH),
    ("assigned to itself", "float k = 5; k = k / 2; return float4(k, 0, 0, 1);", [2.5, 0, 0, 1], BOTH),
    ("compound", "float k = 5; k /= 2; return float4(k, 0, 0, 1);", [2.5, 0, 0, 1], BOTH),
    ("half", "half k = 5; return float4(k / 2, 0, 0, 1);", [2.5, 0, 0, 1], BOTH),
    ("two variables", "float k = 5; float n = 2; return float4(k / n, n / k, 0, 1);", [2.5, 0.4, 0, 1], BOTH),
    ("int divisor", "float k = -5; int n = 2; return float4(k / n, n / k, 0, 1);", [-2.5, -0.4, 0, 1], BOTH),
    ("less than one", "float k = 1; return float4(k / 4, 0, 0, 1);", [0.25, 0, 0, 1], BOTH),
    ("later use", "float k = 5; float q = k / 2; return float4(q * 2, q + 1, q - 1, 1);", [5, 3.5, 1.5, 1], BOTH),
    ("sum, difference, product", "float k = 7; float n = 2; return float4(k + n, k - n, k * n, 1);", [9, 5, 14, 1], BOTH),
    ("exact until the result", "float m = 16777217; float n = 16777216; float o = 1; return float4(m - n, m + o, 0, 1);",
     [1, 16777218, 0, 1], BOTH),
    ("above 24 bits", "float x = 16777221; float y = 3; return float4(x / y, x * y, x - y, x + y);",
     [5592407, 50331664, 16777218, 16777224], BOTH),
    ("zero by a literal zero", "float x = 0; return float4(x / 0, 0, 0, 1);", [0, 0, 0, 1], BOTH),
    ("sign of a half zero", "half x = 0; int y = -2; return float4(1 / (x / y), 1 / (x * y), 0, 1);",
     [float("inf"), float("inf"), 0, 1], BOTH),
    ("sign of a float zero", "float x = 0; int y = -2; return float4(1 / (x / y), 1 / (x * y), 0, 1);",
     [float("-inf"), float("-inf"), 0, 1], BOTH),
    ("zero by zero", "float m = 0; float n = 0; return float4(m / n, m - n, 0, 1);", [0, 0, 0, 1], BOTH),
    ("return value", "return float4(g() / 2, 0, 0, 1);", [2.5, 0, 0, 1], BOTH),
    ("argument", "return float4(f(5), h(5, 2), 0, 1);", [2.5, 2.5, 0, 1], BOTH),
    ("condition", "float k = 5; float r = 0; if (k / 2 > 2.2) r = 1; return float4(r, 0, 0, 1);", [1, 0, 0, 1], BOTH),
    ("static const", "return float4(K / 2, 0, 0, 1);", [2.5, 0, 0, 1], BOTH),
    ("ints stay ints", "int k = 5; int n = -5; return float4(k / 2, n / 2, 5 / 2, 1);", [2, -2, 2, 1], BOTH),
    ("int quotient to float", "int k = 5; float q = k / 2; return float4(q, 0, 0, 1);", [2, 0, 0, 1], BOTH),
]


def main():
    if len(sys.argv) != 2:
        print("usage: float_constant_division_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="float_constant_division_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for name, body, want, stages in CASES:
            for stage in stages:
                semantic = "COLOR" if stage == "fp" else "POSITION"
                cg.write_text(f"{HELPERS}float4 main(float4 a : TEXCOORD0) : {semantic} {{ {body} }}\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30, env=env)
                got = problem = None
                if r.returncode or not out.is_file():
                    problem = f"rc={r.returncode} {r.stderr.strip()[:160]}"
                else:
                    try:
                        if stage == "vp":
                            got = vp_eval.evaluate(out.read_bytes(), {}, inputs={8: list(INPUT)}, binary32=True,
                                                   predication=True).get(0)
                        else:
                            got = fp_eval.evaluate(out.read_bytes(), {"TEX0": list(INPUT)}, out_lanes=(0, 1, 2, 3))
                    except (fp_eval.Unmodelled, fp_eval.UndefinedValue, vp_eval.UndefinedValue) as exc:
                        problem = f"{type(exc).__name__}: {exc}"
                if problem is None and (not got or None in got or
                                        not all(g == w or abs(g - w) <= 1e-3 for g, w in zip(got, want))):
                    problem = f"got={got} want={want}"
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
    print(f"float-constant-division: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
