#!/usr/bin/env python3
"""A loop whose condition is a constant in every round is expanded.

The rounds of these loops are known when the program is compiled, but only
one shape of `for` was recognised.  The values are those of the established
compiler, except for a constant on the left of the comparison (`3 > i`): it
leaves those loops out, and the rounds here are the ones the source asks for.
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
HELPERS = """float w(float x) { int i = 0; while (i < 3) { x += i + 1; i++; } return x; }
float d(float x) { int i = 0; do { x += i + 1; i++; } while (i < 3); return x; }
float h(float x) { for (half i = 0; i < 3; i++) x += i + 1; return x; }
static const int N = 3;
"""
BOTH = ("fp", "vp")
# (name, statements that change r, r)
CASES = [
    ("half counter", "for (half i = 0; i < 3; i++) r += i + 1;", 6),
    ("half counter, <=", "for (half i = 0; i <= 3; i++) r += i + 1;", 10),
    ("half counter down", "for (half i = 3; i > 0; i--) r += i + 1;", 9),
    ("half counter, step 0.5", "for (half i = 0; i < 4; i += 0.5) r += i + 1;", 22),
    ("half counter, start 0.5", "for (half i = 0.5; i < 3; i++) r += i + 1;", 7.5),
    ("half counter, bound 2.5", "for (half i = 0; i < 2.5; i++) r += i + 1;", 6),
    ("half counter, step 0.1", "for (half i = 0; i < 1; i += 0.1) r += 1;", 10),
    ("step i = i + 2", "for (int i = 0; i < 6; i = i + 2) r += i + 1;", 9),
    ("step i = 2 + i", "for (float i = 0; i < 6; i = 2 + i) r += i + 1;", 9),
    ("step i = i - 2", "for (float i = 6; i > 0; i = i - 2) r += i + 1;", 15),
    ("step i = i * 2", "for (int i = 1; i < 9; i = i * 2) r += 1;", 4),
    ("step i /= 2", "for (int i = 9; i > 0; i /= 2) r += 1;", 4),
    ("step a variable", "int s = 2; for (float i = 0; i < 6; i += s) { r += i + 1; s = 1; }", 21),
    ("no start", "int i = 0; for (; i < 3; i++) r += i + 1;", 6),
    ("no step", "for (int i = 0; i < 3;) { r += 1; i++; }", 3),
    ("two counters", "for (int i = 0, j = 0; i < 3; i++, j++) r += j;", 3),
    ("two counters that meet", "for (int i = 0, j = 5; i < j; i++, j--) r += j;", 12),
    ("two conditions", "for (int i = 0; i < 3 && i < 5; i++) r += i + 1;", 6),
    ("either condition", "int i = 0; while (i < 2 || i == 2) { r += 1; i++; }", 3),
    ("not", "int i = 0; while (!(i >= 3)) { r += 1; i++; }", 3),
    ("constant on the left", "for (int i = 0; 3 > i; i++) r += i + 1;", 6),
    ("constant on the left, !=", "for (int i = 0; 3 != i; i++) r += i + 1;", 6),
    ("while", "int i = 0; while (i < 3) { r += i + 1; i++; }", 6),
    ("while with a static const", "int i = 0; while (i < N) { r += 1; i++; }", 3),
    ("while that never runs", "int i = 5; while (i < 3) { r += 1; i++; }", 0),
    ("while (false)", "while (false) r += 1;", 0),
    ("while, float steps", "float i = 0; while (i < 1) { r += 1; i += 0.1; }", 10),
    ("while (i++ < 3)", "int i = 0; while (i++ < 3) r += i;", 6),
    ("while (++i < 3)", "int i = 0; while (++i < 3) r += i;", 3),
    ("while (i--)", "int i = 3; while (i--) r += i;", 3),
    ("while with a run-time if", "int i = 0; while (i < 3) { if (a.x > i) r += 1; i++; }", 2),
    ("while under a run-time if", "int i = 0; if (a.x > 0) { while (i < 3) { r += 1; i++; } } r += i * 10;", 33),
    ("counter after the loop", "int i; for (i = 0; i < 5; i = i + 2) r += 1; r += i * 10;", 63),
    ("shadowed counters", "int j = 7; for (int i = 0, j = 0; i < 3; i++, j++) r += j; r += j * 10;", 73),
    ("nested while", "int i = 0; while (i < 3) { int j = 0; while (j < 2) { r += i * 10 + j; j++; } i++; }", 63),
    ("inner bound", "for (half i = 0; i < 4; i++) for (half j = 0; j < i; j++) r += 1;", 6),
    ("array", "float t[3]; int i = 0; while (i < 3) { t[i] = a.x + i; i++; } r = t[0] + t[1] + t[2];", 7.5),
    ("lanes", "int i = 0; while (i < 3) { r += a[i]; i++; }", 3),
    ("do", "int i = 0; do { r += i + 1; i++; } while (i < 3);", 6),
    ("do runs once", "int i = 5; do { r += 1; i++; } while (i < 3);", 1),
    ("do while (false)", "do { r += 2; } while (false);", 2),
    ("64 rounds", "int i = 0; while (i < 64) { r += 1; i++; }", 64),
    ("float halved", "float k = 5; int i = 0; while (k > 1) { r += k; i++; k /= 2; } r += i * 100;", 308.75),
    ("half halved", "half k = 5; int i = 0; while (k > 1) { r += k; i++; k = k / 2; } r += i * 100;", 308.75),
    ("quotient in the condition", "float k = 5; int i = 0; while (i < 3 && k / 2 > 2) { r += k; i++; }", 15),
    ("int below unsigned", "unsigned int k = 1; int i = -1; while (i < k) { r += 1; i++; }", 0),
    ("unsigned above int", "unsigned int k = 1; int i = 0; while (i < 3 && k > -1) { r += 1; i++; }", 0),
    ("unsigned below int", "unsigned int k = 1; int i = 0; while (i < 3 && k < -1) { r += 1; i++; }", 3),
    ("unsigned and float", "unsigned int k = 1; float i = -1; while (i < k) { r += 1; i++; }", 2),
    ("floats above 24 bits differ", "float x = 16777217; float y = 16777216; int i = 0; while (i < 2 && x != y) { r += 1; i++; }", 2),
    ("float above 24 bits is greater", "float k = 16777217; while (k > 16777216) { r += 1; k -= 2; }", 1),
    ("float literals are rounded", "float x = 16777217.0; float y = 16777216; int i = 0; while (i < 2 && x != y) { r += 1; i++; }", 0),
    ("while in a function", "r = w(a.x);", 7.5),
    ("do in a function", "r = d(a.x) + d(a.y);", 11.25),
    ("half counter in a function", "r = h(a.x);", 7.5),
]
# No container may come out of these.
REFUSED = [
    ("run-time bound", "int i = 0; while (i < a.x) { r += 1; i++; }"),
    ("run-time counter", "int i = 0; while (i < 3) { if (a.x > 0) i += 2; else i++; r += 1; }"),
    ("endless", "int i = 0; while (i < 3) r += 1;"),
    ("65 rounds", "int i = 0; while (i < 65) { r += 1; i++; }"),
    # It saturates below 2 in the established compiler.
    ("fixed counter", "fixed i = 0; while (i < 3) { r += 1; i++; }"),
]


def main():
    if len(sys.argv) != 2:
        print("usage: constant_loop_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="constant_loop_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        rows = [(n, b, [r, INPUT[0], 0, 1]) for n, b, r in CASES] + [(n, b, None) for n, b in REFUSED]
        for name, body, want in rows:
            for stage in BOTH:
                semantic = "COLOR" if stage == "fp" else "POSITION"
                cg.write_text(f"{HELPERS}float4 main(float4 a : TEXCOORD0) : {semantic} {{ float r = 0; {body} return float4(r, a.x, 0, 1); }}\n", encoding="ascii")
                out.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                   capture_output=True, text=True, timeout=30, env=env)
                got = problem = None
                if want is None:
                    if r.returncode != 1 or out.exists() or not r.stderr.strip():
                        problem = f"rc={r.returncode}, expected a refusal with a message"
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
                if want is not None and problem is None and (not got or None in got or
                                        not all(abs(g - w) <= 1e-3 for g, w in zip(got, want))):
                    problem = f"got={got} want={want}"
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
    print(f"constant-loop: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
