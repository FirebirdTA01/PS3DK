#!/usr/bin/env python3
"""Nothing after a return in the entry function changes its outputs.

Measured on the established compiler in both stages.  A vertex program went on
after `if (true) return a;`, and its last output store won.
"""
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

RETURNS = "{G}float4 main(float4 a : TEXCOORD0) : {S} {{ {B} }}"
OUT = "{G}void main(float4 a : TEXCOORD0, out float4 o : {S}) {{ {B} }}"
STRUCT = "struct O {{ float4 p : {S}; }}; O main(float4 a : TEXCOORD0) {{ {B} }}"
OUT_STRUCT = "struct O {{ float4 p : {S}; }}; void main(float4 a : TEXCOORD0, out O o) {{ {B} }}"


def times(k):
    return lambda a: [k * v for v in a]


# (name, frame, declarations before main, body, expected output)
CASES = [
    ("literal", RETURNS, "", "if (true) return a; return a * 3;", times(1)),
    ("literal false", RETURNS, "", "if (false) return a; return a * 3;", times(3)),
    ("comparison", RETURNS, "", "if (1 > 0) return a; return a * 3;", times(1)),
    ("bool local", RETURNS, "", "bool q = true; if (q) return a; return a * 3;", times(1)),
    ("int local", RETURNS, "", "int n = 2; if (n == 2) { a.x = 9; return a; } a.x = 4; return a;", lambda a: [9] + a[1:]),
    ("static const", RETURNS, "static const bool K = true; ", "if (K) return a; return a * 3;", times(1)),
    ("block", RETURNS, "", "{ return a; } return a * 3;", times(1)),
    ("nested if", RETURNS, "", "if (true) { if (true) return a; } return a * 3;", times(1)),
    ("else", RETURNS, "", "float4 r = a; if (false) r = a * 2; else return a * 7; return r;", times(7)),
    ("both arms", RETURNS, "", "if (true) return a; else return a * 3;", times(1)),
    ("code after", RETURNS, "", "if (true) { return a; } float4 r = a * 2; return r;", times(1)),
    ("run-time if after", RETURNS, "", "if (true) return a; if (a.x > 0) return a * 2; return a * 3;", times(1)),
    ("loop", RETURNS, "", "for (int i = 0; i < 3; i++) { if (i == 1) return a * (i + 1); } return a * 5;", times(2)),
    ("nested loop", RETURNS, "", "for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) if (i * j == 2) return a * (i + 10 * j); return a * 5;", times(21)),
    ("loop without a hit", RETURNS, "", "for (int i = 0; i < 3; i++) { if (i == 7) return a * 2; } return a * 5;", times(5)),
    ("partial", RETURNS, "", "float4 r; r.xy = a.xy; r.zw = 1; if (true) return r; r.xy = 0; return r;", lambda a: a[:2] + [1, 1]),
    ("helper", RETURNS, "float4 f(float4 x) { if (true) return x; return x * 2; } ", "if (true) return f(a); return f(a * 3);", times(1)),
    ("out", OUT, "", "o = a; if (true) return; o = a * 3;", times(1)),
    ("out false", OUT, "", "o = a; if (false) return; o = a * 3;", times(3)),
    ("out block", OUT, "", "{ o = a; return; } o = a * 3;", times(1)),
    ("out loop", OUT, "", "o = 0; for (int i = 0; i < 4; i++) { o += a; if (i == 1) return; } o = a * 9;", times(2)),
    ("out nested", OUT, "", "o = a; if (true) { o = a * 2; if (true) return; o = a * 4; } o = a * 8;", times(2)),
    ("struct", STRUCT, "", "O o; o.p = a; if (true) return o; o.p = a * 3; return o;", times(1)),
    ("other struct", STRUCT, "", "O o, q; o.p = a; q.p = a * 3; if (true) return o; return q;", times(1)),
    ("out struct", OUT_STRUCT, "", "o.p = a; if (true) return; o.p = a * 3;", times(1)),
]
VECTORS = [[1.5, -2.25, 3.75, -4.5], [-0.5, 2.0, -1.0, 3.0]]


def evaluate(stage, blob, a):
    if stage == "fp":
        return fp_eval.evaluate(blob, {"TEX0": list(a)})
    return vp_eval.evaluate(blob, {}, inputs={8: list(a)}, binary32=True, predication=True).get(0)


def main():
    if len(sys.argv) != 2:
        print("usage: entry_early_return_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="entry_early_return_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for stage in ("fp", "vp"):
            for name, frame, before, body, want in CASES:
                cg.write_text(frame.format(G=before, S="COLOR" if stage == "fp" else "POSITION", B=body) + "\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30)
                problem = None
                if r.returncode or not out.is_file():
                    problem = f"rc={r.returncode} {r.stderr.strip()[:200]}"
                for a in VECTORS if problem is None else ():
                    try:
                        got = evaluate(stage, out.read_bytes(), a)
                    except (fp_eval.Unmodelled, fp_eval.UndefinedValue) as exc:
                        problem = f"{type(exc).__name__}: {exc}"
                        break
                    if not got or None in got or not all(abs(g - w) <= 1e-3 for g, w in zip(got, want(a))):
                        problem = f"a={a} got={got} want={want(a)}"
                        break
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
    print(f"entry-early-return: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
