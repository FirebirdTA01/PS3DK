"""An int is converted to unsigned next to an unsigned int in constant code.

`-1 < k` with an unsigned k compared as floats and was true.  The values are
those of the established compiler; it does not convert a run-time int either.
One row differs on purpose: `for (int i = -1; i > k; i++)` runs once here, as in
C.  The established compiler's vertex program runs it 0 times, although its own
`-1 > k` outside a loop is true.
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
HELPERS = "static const unsigned int LARGE = 4294967295; unsigned int three() { return 3; }\n"
BOTH = ("fp", "vp")
# (name, body, result or refusal, stages)
CASES = [
    ("less", "unsigned int k = 1; int i = -1; return float4((i < k) ? 2 : 3, (k < i) ? 2 : 3, (k < -1) ? 2 : 3, 1);",
     [3, 2, 2, 1], BOTH),
    ("less or equal", "unsigned int k = 1; int i = -1; return float4((i <= k) ? 2 : 3, (k <= i) ? 2 : 3, (k <= -1) ? 2 : 3, 1);",
     [3, 2, 2, 1], BOTH),
    ("greater", "unsigned int k = 1; int i = -1; return float4((i > k) ? 2 : 3, (k > i) ? 2 : 3, (k > -1) ? 2 : 3, 1);",
     [2, 3, 3, 1], BOTH),
    ("greater or equal", "unsigned int k = 1; int i = -1; return float4((i >= k) ? 2 : 3, (k >= i) ? 2 : 3, (k >= -1) ? 2 : 3, 1);",
     [2, 3, 3, 1], BOTH),
    ("equal", "unsigned int k = 1; int i = -1; return float4((i == k) ? 2 : 3, (k == i) ? 2 : 3, (k == -1) ? 2 : 3, 1);",
     [3, 3, 3, 1], BOTH),
    ("not equal", "unsigned int k = 1; int i = -1; return float4((i != k) ? 2 : 3, (k != i) ? 2 : 3, (k != -1) ? 2 : 3, 1);",
     [2, 2, 2, 1], BOTH),
    ("largest unsigned int", "unsigned int k = 4294967295; int i = -1; return float4((i == k) ? 2 : 3, (i < k) ? 2 : 3, 0, 1);",
     [2, 3, 0, 1], BOTH),
    ("both large", "int i = -2; unsigned int k = 4294967295; return float4(i < k, i == k, i > k, i != k);", [1, 0, 0, 1], BOTH),
    ("two large ints", "int i = 16777217; int k = 16777216; return float4(i > k, i == k, i < k, i != k);", [1, 0, 0, 1], BOTH),
    ("large vector", "int4 p = int4(-1, -2, 1, 5); unsigned int k = 4294967295; bool4 b = p < k; return float4(b);",
     [0, 1, 1, 1], BOTH),
    ("vector plus an int", "int4 p = int4(-1, -2, 1, 5); unsigned int k = 3; bool4 b = p + 0 < k; return float4(b);",
     [0, 0, 1, 0], BOTH),
    ("after a compound assignment", "int i = -1; unsigned int k = 1; i += 0; return float4((i < k) ? 2 : 3, (k < i) ? 2 : 3, i + 4, 1);",
     [3, 2, 3, 1], BOTH),
    ("compound assignment as operand", "int i = 0; unsigned int k = 1; return float4(((i -= 1) < k) ? 2 : 3, i, 0, 1);",
     [3, -1, 0, 1], BOTH),
    ("vector after a compound assignment", "int2 i = int2(-1, 0); unsigned int k = 1; i *= 1; bool2 b = i < k; return float4(b, i);",
     [0, 1, -1, 0], BOTH),
    ("condition", "unsigned int k = 1; int i = -1; float r = 3; if (i < k) r = 2; return float4(r, 0, 0, 1);",
     [3, 0, 0, 1], BOTH),
    ("bool variable", "unsigned int k = 1; int i = -1; bool b = i < k; return float4(b, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("not", "unsigned int k = 1; int i = -1; return float4((!(i < k)) ? 2 : 3, 0, 0, 1);",
     [2, 0, 0, 1], BOTH),
    ("int expression", "unsigned int k = 1; int i = 2; return float4((i - 3 < k) ? 2 : 3, 0, 0, 1);",
     [3, 0, 0, 1], BOTH),
    ("int vector", "int2 i = int2(-1, 2); unsigned int k = 3; bool2 b = i < k; return float4(b, 0, 1);",
     [0, 1, 0, 1], BOTH),
    ("positive int", "unsigned int k = 3; int i = 2; return float4((i < k) ? 2 : 3, 0, 0, 1);",
     [2, 0, 0, 1], BOTH),
    ("two ints", "int k = 1; int i = -1; return float4((i < k) ? 2 : 3, 0, 0, 1);",
     [2, 0, 0, 1], BOTH),
    ("float", "unsigned int k = 1; float i = -1; return float4((i < k) ? 2 : 3, 0, 0, 1);",
     [2, 0, 0, 1], BOTH),
    ("run-time int", "unsigned int k = 1; int i = (int)a.x - 9; return float4((i < k) ? 2 : 3, 0, 0, 1);",
     [2, 0, 0, 1], BOTH),
    ("run-time unsigned", "unsigned int k = (unsigned int)a.x; int i = -1; return float4((i < k) ? 2 : 3, 0, 0, 1);",
     [3, 0, 0, 1], BOTH),
    ("for from below zero", "unsigned int k = 3; float r = 0; for (int i = -1; i < k; i++) r += 1; return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for with a sum as bound", "unsigned int k = 3; float r = 0; for (int i = -1; i < k + 1; i++) r += 1; return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for from a variable", "unsigned int k = 3; int m = -1; float r = 0; for (int i = m; i <= k; i++) r += 1; return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for until below zero", "unsigned int k = 3; float r = 0; for (int i = -1; i > k; i++) r += 1; return float4(r, 0, 0, 1);",
     [1, 0, 0, 1], BOTH),
    ("for from a product", "unsigned int k = 3; int m = -1; float r = 0; for (int i = m * 1; i < k; ++i) r += 1;  return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for from a float", "unsigned int k = 3;  float r = 0; for (int i = -1.0; i < k; ++i) r += 1;  return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for from a cast", "unsigned int k = 3;  float r = 0; for (int i = (int)-1.0; i < k; ++i) r += 1;  return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for from m++", "unsigned int k = 3; int m = -1; float r = 0; for (int i = m++; i < k; ++i) r += 1; r += m * 10; return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for from minus one, bound k * 1", "unsigned int k = 3;  float r = 0; for (int i = -1; i < k * 1; ++i) r += 1;  return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for from minus one, bound k / 1", "unsigned int k = 3;  float r = 0; for (int i = -1; i < k / 1; ++i) r += 1;  return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("for from minus one, bound a cast", "unsigned int k = 3;  float r = 0; for (int i = -1; i < (unsigned int)3; ++i) r += 1;  return float4(r, 0, 0, 1);",
     [0, 0, 0, 1], BOTH),
    ("static const bound", "int i = -2; return float4(i < LARGE, i == LARGE, i > LARGE, i != LARGE);", [1, 0, 0, 1], BOTH),
    ("for with a cast bound", "unsigned int k = 3; int i; float r = 0; for (i = -2; i < (unsigned int)k; i++) r += 1; return float4(r, i, 0, 1);",
     [0, -2, 0, 1], BOTH),
    # The established compiler runs no round in these two.  We refuse them,
    # because a hardware loop would run four.
    ("for with an array element as bound",
     "unsigned int q[2] = {3, 4}; int i; float r = 0; for (i = -1; i < q[0]; i++) r += 1; return float4(r, i, 0, 1);",
     "an int below zero next to an unsigned bound", BOTH),
    ("for with a call as bound", "int i; float r = 0; for (i = -1; i < three(); i++) r += 1; return float4(r, i, 0, 1);",
     "an int below zero next to an unsigned bound", BOTH),
    ("for up to not equal", "unsigned int k = 3; int i; float r = 0; for (i = -1; i != k; i++) r += 1; return float4(r, i, 0, 1);",
     [4, 3, 0, 1], BOTH),
    ("cast to unsigned", "int i = -1; return float4((unsigned int)i / 65536, (unsigned int)i % 10, 0, 1);",
     [65535, 5, 0, 1], BOTH),
    ("cast to int", "unsigned int k = 4294967295; unsigned int n = 5; return float4((int)k, (int)n, 0, 1);",
     [-1, 5, 0, 1], BOTH),
    ("cast of a run-time value", "int i = (int)a.x - 9; unsigned int k = (unsigned int)a.x; return float4((unsigned int)i, (int)k - 3, 0, 1);",
     [-8, -2, 0, 1], BOTH),
]


def main():
    if len(sys.argv) != 2:
        print("usage: unsigned_comparison_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="unsigned_comparison_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for name, body, want, stages in CASES:
            for stage in stages:
                semantic = "COLOR" if stage == "fp" else "POSITION"
                cg.write_text(f"{HELPERS}float4 main(float4 a : TEXCOORD0) : {semantic} {{ {body} }}\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30, env=env)
                got = problem = None
                if isinstance(want, str):
                    if r.returncode != 1 or out.exists() or want not in r.stderr:
                        problem = f"expected the refusal '{want}', rc={r.returncode} {r.stderr.strip()[:160]}"
                elif r.returncode or not out.is_file():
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
                if problem is None and not isinstance(want, str) and (not got or None in got or
                                        not all(g == w or abs(g - w) <= 1e-3 for g, w in zip(got, want))):
                    problem = f"got={got} want={want}"
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
    print(f"unsigned-comparison: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
