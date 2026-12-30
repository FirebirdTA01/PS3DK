#!/usr/bin/env python3
"""A compound assignment on a bool stores 0 or 1 when the other side is a number.

Measured on the established compiler in both stages: q += v, -=, *= and /=
with a float, half, fixed or int v store (q op v) != 0.  bool += bool stays a
bool operation and keeps 2.  With an int, / and % are whole-number operations.
"""
import math
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

OPS = {"+=": lambda p, q: p + q, "-=": lambda p, q: p - q, "*=": lambda p, q: p * q, "/=": lambda p, q: p / q,
       "%=": math.fmod}
# (name, vector source, scalar source, lane value); a's lanes are exact in half and fixed
RIGHT = [("float", "a", "a.x", float), ("half", "((half4)a)", "((half)a.x)", float),
         ("int", "((int4)a)", "((int)a.x)", lambda v: float(int(v))),
         ("bool", "((bool4)a)", "((bool)a.x)", None)]
# (name, declaration, target, target's lanes in q, result expression)
TARGETS = [
    ("scalar", "bool q = (bool)b.x;", "q", [0], "float4(q, 0, 0, 1)", 1),
    ("vector", "bool2 q = (bool2)b.xy;", "q", [0, 1], "float4(q, 0, 1)", 2),
    ("vector4", "bool4 q = (bool4)b;", "q", [0, 1, 2, 3], "float4(q)", 4),
    ("lane", "bool4 q = (bool4)b;", "q.y", [1], "float4(q)", 4),
    ("mask", "bool4 q = (bool4)b;", "q.zx", [2, 0], "float4(q)", 4),
    ("element", "bool2 q[2]; q[0] = (bool2)b.xy; q[1] = (bool2)b.xy;", "q[1]", [0, 1], "float4(q[1], 0, 1)", 2),
    ("member", "S s; s.q = (bool2)b.xy;", "s.q", [0, 1], "float4(s.q, 0, 1)", 2),
    ("result", "bool2 q = (bool2)b.xy; float2 r;", "r = (q", [0, 1], "float4(r, 0, 1)", 2),
    ("returned", "", "g", [0, 1], "float4(g(a, b), 0, 1)", 2),
]
# b is a truth pattern; a cancels some sums: 1 + -1 and 1 - 1 are false.
VECTORS = [([-1.0, 1.0, -1.0, 0.5], [1.0, 1.0, 0.0, 2.0]), ([1.0, -1.0, 2.0, -0.25], [3.0, 1.0, -1.0, 0.0])]
# Divisors that tell a whole-number quotient and remainder from a float one;
# 1 / -3 is no half value, so only for int.
WHOLE = ([2.0, -3.0, -1.0, 2.0], [1.0, 1.0, 0.0, 1.0])
ZEROS = ([0.0, 0.0, 2.0, 0.0], [1.0, 0.0, 1.0, 1.0])


def source(stage, decl, target, op, value, result):
    helper = body = ""
    if target == "g":
        helper = f"bool2 g(float4 a, float4 b) {{ bool2 q = (bool2)b.xy; return q {op} {value}; }}\n"
    else:
        body = f"{decl} {target} {op} {value}{')' if '(' in target else ''}; "
    return (f"struct S {{ bool2 q; }};\n{helper}float4 main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : "
            f"{'COLOR' if stage == 'fp' else 'POSITION'} {{ {body}return {result}; }}\n")


def evaluate(stage, blob, a, b):
    if stage == "fp":
        return fp_eval.evaluate(blob, {"TEX0": list(a), "TEX1": list(b)})
    return vp_eval.evaluate(blob, {}, inputs={8: list(a), 9: list(b)}, binary32=True, predication=True).get(0)


def expected(op, convert, whole, lanes, width, splat, a, b):
    q = [float(v != 0) for v in b]
    out = list(q)
    for i, lane in enumerate(lanes):
        v = a[0 if splat else i]
        r = OPS[op](q[lane], float(v != 0) if convert is None else convert(v))
        if whole:
            r = math.trunc(r)
        out[lane] = r if convert is None else float(r != 0)
    return (out[:width] + [0.0, 0.0, 0.0, 1.0][width:])[:4]


def main():
    if len(sys.argv) != 2:
        print("usage: bool_compound_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="bool_compound_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for stage in ("fp", "vp"):
            for tname, decl, target, lanes, result, width in TARGETS:
                for op in OPS:
                    for rname, vector, scalar, convert in RIGHT:
                        if op == "%=" and rname != "int":
                            continue
                        for splat in (False, True):
                            label = f"{stage} {tname} {op} {rname}{' scalar' if splat else ''}"
                            cg.write_text(source(stage, decl, target, op, scalar if splat else vector, result), encoding="ascii")
                            out.unlink(missing_ok=True)
                            r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                               capture_output=True, text=True, timeout=30)
                            problem = None
                            if r.returncode or not out.is_file():
                                problem = f"rc={r.returncode} {r.stderr.strip()}"
                            for a, b in (VECTORS + ([] if op in ("/=", "%=") else [ZEROS]) + ([WHOLE] if rname == "int" else [])) if problem is None else ():
                                if op in ("/=", "%=") and rname == "int" and any(int(v) == 0 for v in a):
                                    a = [v if int(v) else 1.0 for v in a]
                                got = evaluate(stage, out.read_bytes(), a, b)
                                want = expected(op, convert, rname == "int", lanes, width, splat, a, b)
                                if not got or not all(abs(g - w) <= 1e-3 for g, w in zip(got, want)):
                                    problem = f"a={a} b={b} got={got} want={want}"
                                    break
                            if problem:
                                failed += 1
                                print(f"FAIL {label}: {problem}", file=sys.stderr)
                            else:
                                passed += 1
            for decl in ("bool q", "bool2 q"):
                for value in ("a", "((half4)a)", "((fixed4)a)"):
                    label = f"{stage} refused {decl} %= {value}"
                    cg.write_text(f"float4 main(float4 a : TEXCOORD0) : {'COLOR' if stage == 'fp' else 'POSITION'} "
                                  f"{{ {decl} = true; q %= {value}; return float4(q.x, 1, 2, 3); }}\n", encoding="ascii")
                    out.unlink(missing_ok=True)
                    r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                       capture_output=True, text=True, timeout=30)
                    if r.returncode == 1 and not out.exists() and "C1021" in r.stderr:
                        passed += 1
                    else:
                        failed += 1
                        print(f"FAIL {label}: rc={r.returncode} {r.stderr.strip()}", file=sys.stderr)
    print(f"bool-compound: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
