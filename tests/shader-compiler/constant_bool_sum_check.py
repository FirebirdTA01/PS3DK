#!/usr/bin/env python3
"""A sum of constant bools keeps its number.

Measured on the established compiler: `true + true` is 2 and `false - true`
is -1, also after a bool variable, argument or return value.  A `!` of such a
sum is 0.  The sums were folded to 1.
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
HELPERS = """struct S { bool b; };
float f(bool x) { return x; }
float2 g(bool2 x) { return x; }
bool h() { return true + true; }
float d(bool x = true + true) { return x; }
"""
BOTH = ("fp", "vp")
# (name, body, result, stages)
CASES = [
    ("sum", "return float4(true + true, 0, 0, 1);", [2, 0, 0, 1], BOTH),
    ("difference", "return float4(false - true, 0, 0, 1);", [-1, 0, 0, 1], BOTH),
    ("sum of one", "return float4(true + false, true - true, 0, 1);", [1, 0, 0, 1], BOTH),
    ("variable", "bool q = true + true; return float4(q, 0, 0, 1);", [2, 0, 0, 1], BOTH),
    ("assignment", "bool q = false; q = true + true; return float4(q, 0, 0, 1);", [2, 0, 0, 1], BOTH),
    ("vector variable", "bool2 q = true + true; return float4(q, 0, 1);", [2, 2, 0, 1], BOTH),
    ("vector assignment", "bool3 q; q = true + true; return float4(q, 1);", [2, 2, 2, 1], BOTH),
    ("one lane", "bool2 q = true; q.x = true + true; return float4(q, 0, 1);", [2, 1, 0, 1], BOTH),
    ("sum of a sum", "bool q = true + true; bool r = q + true; return float4(r, q, 0, 1);", [3, 2, 0, 1], BOTH),
    ("argument", "return float4(f(true + true), 0, 0, 1);", [2, 0, 0, 1], BOTH),
    ("vector argument", "return float4(g(true + true), 0, 1);", [2, 2, 0, 1], BOTH),
    ("return value", "return float4(h(), 0, 0, 1);", [2, 0, 0, 1], BOTH),
    ("default argument", "return float4(d(), 0, 0, 1);", [2, 0, 0, 1], BOTH),
    ("struct member", "S s; s.b = true + true; return float4(s.b, 0, 0, 1);", [2, 0, 0, 1], BOTH),
    ("array element", "bool t[2] = {true + true, false}; return float4(t[0], t[1], 0, 1);", [2, 0, 0, 1], BOTH),
    ("with a number", "return float4((true + true) + a.x, (true + true) * a.x, 0, 1);", [3.5, 3, 0, 1], BOTH),
    ("not", "return float4(!(true + true), 0, 0, 1);", [0, 0, 0, 1], BOTH),
    ("not of a difference", "return float4(!(false - true), 0, 0, 1);", [0, 0, 0, 1], BOTH),
    ("not of a run-time sum", "bool p = a.x > 0; return float4(!(p + p), 0, 0, 1);", [0, 0, 0, 1], BOTH),
    ("condition", "return float4((true + true) ? a.x : a.y, 0, 0, 1);", [1.5, 0, 0, 1], BOTH),
    # A vertex program refuses the two returns of this one.
    ("if", "bool q = true + true; if (q) return a; return float4(0, 0, 0, 1);", INPUT, ("fp",)),
    ("selected", "bool q = (a.x > 0) ? (true + true) : false; return float4(q, 0, 0, 1);", [2, 0, 0, 1], BOTH),
]


def main():
    if len(sys.argv) != 2:
        print("usage: constant_bool_sum_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="constant_bool_sum_") as td:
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
                                        not all(abs(g - w) <= 1e-3 for g, w in zip(got, want))):
                    problem = f"got={got} want={want}"
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
    print(f"constant-bool-sum: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
