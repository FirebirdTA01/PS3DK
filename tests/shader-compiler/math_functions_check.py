"""sinh, cosh, tanh, ldexp, frexp and sincos, and the arguments modf, frexp and sincos write.

The values are the functions' definitions; the established compiler gives the
same ones and refuses the same calls.  frexp gives 0.5 <= |m| < 1, and 0 and 0
for 0; its values just below a power of two are exact here, the established
compiler gives a mantissa just below 0.5 there.  tanh reaches 1 and -1 for large
arguments.  ldexp multiplies by 2^n, so n above 127 overflows, as there.
"""
import math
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
HELPERS = """float viaHelper(float x) { float e; float m = frexp(x, e); return m + e; }
void viaOut(float x, out float e) { frexp(x, e); }
void write(out float2 q) { q = 1; }
struct Parts { float e; float m; };
"""
BOTH = ("fp", "vp")


def scalar_op(function):
    """A fragment opcode that reads lane x and writes one value, rounded to a float, to every lane."""
    return lambda lanes: [(0,)], lambda source: [fp_eval.f32(function(source[0]))] * 4


def exp2(value):
    try:
        return 2.0 ** value
    except OverflowError:
        return math.inf


def log2(value):
    return math.log2(value) if value > 0 else -math.inf if value == 0 else math.nan


FP_OPS = {0x1C: scalar_op(exp2), 0x1D: scalar_op(log2), 0x22: scalar_op(math.cos), 0x23: scalar_op(math.sin)}
X, Y, Z, W = INPUT
RUNTIME_TRIG = ("fp",)  # the vertex evaluator does not model SIN and COS
# (name, body, result or refusal, stages)
CASES = [
    ("sinh", "return sinh(a);", [math.sinh(v) for v in INPUT], BOTH),
    ("cosh", "return cosh(a);", [math.cosh(v) for v in INPUT], BOTH),
    ("tanh", "return tanh(a);", [math.tanh(v) for v in INPUT], BOTH),
    ("small arguments", "return float4(sinh(a.x / 100), cosh(a.x / 100), tanh(a.x / 100), tanh(-a.x / 100));",
     [math.sinh(X / 100), math.cosh(X / 100), math.tanh(X / 100), math.tanh(-X / 100)], BOTH),
    ("large tanh", "return float4(tanh(a.x * 12), tanh(-a.x * 12), tanh(a.x * 25), tanh(-a.x * 25));", [1, -1, 1, -1], BOTH),
    ("tanh past the largest exponential", "return float4(tanh(a.x * 60), tanh(-a.x * 60), 0, 1);", [1, -1, 0, 1], ("fp",)),
    # A half times log2(e) is a half multiplication in fragment programs, as in
    # exp(half); the evaluator does not take a constant no half can hold there.
    ("half", "half3 h = (half3)a.xyz; return float4(sinh(h.x), cosh(h.y), tanh(h.z), 1);",
     [math.sinh(X), math.cosh(Y), math.tanh(Z), 1], ("vp",)),
    ("sinh and cosh near the largest float", "return float4(sinh(a.x + 87.5), cosh(a.x + 87.5), sinh(-a.x - 87.5), cosh(-a.x - 87.5)) * 1e-38;",
     [math.sinh(89) * 1e-38, math.cosh(89) * 1e-38, -math.sinh(89) * 1e-38, math.cosh(89) * 1e-38], BOTH),
    ("half zero", "half h = (half)a.x - 1.5; return float4(sinh(h), cosh(h), tanh(h), 1);", [0, 1, 0, 1], ("vp",)),
    ("frexp at the limits of half, exponents",
     "half4 h = (half4)float4(a.x - 1.5, (a.x - 0.5) * 0.000000059604644775390625, a.x + 6.49609375, a.x + 65502.5); half4 e; half4 m = frexp(h, e); return e;",
     [0, -23, 3, 16], BOTH),
    ("frexp at the limits of half, mantissas",
     "half4 h = (half4)float4(a.x - 1.5, (a.x - 0.5) * 0.000000059604644775390625, a.x + 6.49609375, a.x + 65502.5); half4 e; half4 m = frexp(h, e); return m * 2048;",
     [0, 1024, 2047, 2047], BOTH),
    ("frexp of a small half", "half e, h = (half)a.x * 0.00006103515625; half m = frexp(h, e); half g, z = 0, n = frexp(h * z, g); return float4(m, e, n, g);", [0.75, -13, 0, 0], BOTH),
    ("literals", "return float4(sinh(1), cosh(1.0), tanh(1), sinh(0.0));", [math.sinh(1), math.cosh(1), math.tanh(1), 0], BOTH),
    ("literal vector", "float2 s = sinh(float2(1, -2)); return float4(s, tanh(float2(0, 200)));",
     [math.sinh(1), math.sinh(-2), 0, 1], BOTH),
    ("ldexp", "return ldexp(a, float4(3, -3, 0.5, 0));", [X * 8, Y / 8, Z * math.sqrt(2), W], BOTH),
    ("ldexp of run-time values", "return float4(ldexp(a.x, a.y), ldexp(a.x, a.w), ldexp(a.xy, a.x));",
     [X * 2 ** Y, X * 2 ** W, X * 2 ** X, Y * 2 ** X], BOTH),
    ("ldexp of ints", "return float4(ldexp(3, 2), ldexp(a.x, 2), ldexp(a.xy, int2(1, 2)));", [12, X * 4, X * 2, Y * 4], BOTH),
    ("ldexp cut to the shorter vector", "return float4(ldexp(a.xyz, a.xy), 0, 1);", [X * 2 ** X, Y * 2 ** Y, 0, 1], BOTH),
    ("frexp mantissa", "float4 e; return frexp(a, e);", [math.frexp(v)[0] for v in INPUT], BOTH),
    ("frexp exponent", "float4 e; float4 m = frexp(a, e); return e;", [math.frexp(v)[1] for v in INPUT], BOTH),
    ("frexp of powers of two", "float4 e; float4 m = frexp(float4(a.x + 0.5, a.x - 1, -a.x - 2.5, a.x - 1.25), e); return m * 100 + e;",
     [52, 50, -47, 49], BOTH),
    # The logarithm of these rounds up to a whole number.
    ("frexp just below a power of two",
     "float x = a.x + 6.499999523162842; float y = a.x - 0.50000005960464477; float2 e; float2 m = frexp(float2(x, -y), e); return float4((1 - abs(m)) * 16777216, e);",
     [1, 1, 3, 0], BOTH),
    ("frexp of zero", "float2 e; float2 m = frexp(float2(a.x - 1.5, a.x), e); return float4(m, e);", [0, 0.75, 0, 1], BOTH),
    ("frexp of small and large values", "float2 e; float2 m = frexp(float2(a.x * 1e-30, a.x * 1e30), e); return float4(m, e);",
     [math.frexp(X * 1e-30)[0], math.frexp(X * 1e30)[0], math.frexp(X * 1e-30)[1], math.frexp(X * 1e30)[1]], BOTH),
    ("frexp of literals", "float2 e; float2 m = frexp(float2(8, -0.3), e); float z; return float4(m, e.x + e.y, frexp(0.0, z) + z);",
     [0.5, -0.6, 3, 0], BOTH),
    ("frexp in a helper", "float e; viaOut(a.x, e); return float4(viaHelper(a.x), e, 0, 1);", [1.75, 1, 0, 1], BOTH),
    ("frexp into a member and an element", "Parts p; p.m = frexp(a.x, p.e); float q[2]; q[0] = frexp(a.z, q[1]); return float4(p.m, p.e, q[0], q[1]);",
     [0.75, 1, 0.9375, 2], BOTH),
    ("frexp into its own argument", "float x = a.x; float m = frexp(x, x); return float4(m, x, 0, 1);", [0.75, 1, 0, 1], BOTH),
    ("frexp under a condition", "float i = 5, k = 5; if (a.x > 0) frexp(a.x, i); if (a.y > 0) frexp(a.x, k); return float4(i, k, 0, 1);",
     [1, 5, 0, 1], BOTH),
    ("frexp in a loop", "float i = 5, r = 0; for (int k = 0; k < 2; k++) r += frexp(a.x + k, i); return float4(r, i, 0, 1);",
     [1.375, 2, 0, 1], BOTH),
    ("frexp of a half", "float e; half g; float m = frexp((half)a.x, e); half n = frexp((half)a.x, g); return float4(m, e, n, g);",
     [0.75, 1, 0.75, 1], BOTH),
    ("sincos of a literal", "float s, c; sincos(1.0, s, c); float2 q; sincos(1, q.y, q.x); return float4(s, c, q);",
     [math.sin(1), math.cos(1), math.cos(1), math.sin(1)], BOTH),
    ("sincos of a literal vector", "float2 s, c; sincos(float2(1, 2), s, c); return float4(s, c);",
     [math.sin(1), math.sin(2), math.cos(1), math.cos(2)], BOTH),
    ("sincos into one variable", "float s; sincos(1.0, s, s); float x = 1.0, c; sincos(x, x, c); return float4(s, x, c, 1);",
     [math.cos(1), math.sin(1), math.cos(1), 1], BOTH),
    ("sincos chooses both targets first",
     "float v = 1; float q[2] = {4, 5}; sincos(1, v, q[(int)v]); return float4(v, q[0], q[1], 3);", [math.sin(1), 4, math.cos(1), 3], BOTH),
    ("sincos into an element chosen by another",
     "float q[2] = {1.0, 2.0}; sincos(1, q[0], q[(int)q[0]]); return float4(q[0], q[1], 0, 1);", [math.sin(1), math.cos(1), 0, 1], BOTH),
    ("sincos steps an index twice",
     "float q[3] = {4, 5, 6}; int i = 0; sincos(1, q[i++], q[i++]); return float4(q[0], q[1], q[2], i);", [math.sin(1), math.cos(1), 6, 2], BOTH),
    ("sincos with an index known only after the first write",
     "float q[2] = {4, 5}; float v = a.x; sincos(1, v, q[(int)v]); return float4(v, q[0], q[1], 3);", "needs a constant index", BOTH),
    ("cast of a float set from a whole number", "float v = 1, w = -3; half h = 2; float q[3] = {4, 5, 6}; q[(int)v] = 9; q[(int)h] = 7; return float4(q[1], q[2], (int)w, (int)v / 2);",
     [9, 7, -3, 0], BOTH),
    ("sincos into overlapping components", "float4 v = a; sincos(float2(1, 2), v.xy, v.yz); return v;",
     [math.sin(1), math.cos(1), math.cos(2), W], BOTH),
    ("sincos", "float s, c; sincos(a.x, s, c); return float4(s, c, 0, 1);", [math.sin(X), math.cos(X), 0, 1], RUNTIME_TRIG),
    ("sincos of a half", "float2 s, c; sincos((half2)a.xy, s, c); return float4(s, c);",
     [math.sin(X), math.sin(Y), math.cos(X), math.cos(Y)], RUNTIME_TRIG),
    ("modf of a half and of an int", "float i, k; float f = modf((half)a.x, i); float g = modf(3, k); return float4(f, i, g, k);",
     [0.5, 1, 0, 3], BOTH),
    ("first argument cut to the outputs' width",
     "float2 e, i; float2 m = frexp(a, e); float2 f = modf(a.xyz, i); half2 h; half2 n = frexp((half3)a.xyz, h); return float4(m, e + n - m) + float4(0, 0, f + i);",
     [0.75, -0.5625, 1 + X, 2 + Y], BOTH),
    ("outputs in another order", "float4 v = a; v.wz = frexp(a.xy, v.yx); return v;", [2, 1, -0.5625, 0.75], BOTH),
    ("write through two swizzles", "float4 v = a; float2 m = frexp(a.xy, v.yx.yx); return float4(m, v.xy);", [0.75, -0.5625, 1, 2], BOTH),
    ("own function of that name", "float sinh(float x) { return 7; }|return float4(sinh(1), 0, 0, 1);", [7, 0, 0, 1], BOTH),
    ("variable of that name", "float tanh = 3; return float4(tanh, 0, 0, 1);", [3, 0, 0, 1], BOTH),
] + [
    (f"{call} is {code}", f"{decl} {call}; return a;", code, BOTH) for decl, call, code in (
        ("half e;", "frexp(a.x, e)", "C1113"), ("int e;", "frexp(a.x, e)", "C1113"), ("float e;", "frexp(a.xy, e)", "C1113"),
        ("const float e = 1;", "frexp(a.x, e)", "C1112"), ("", "frexp(a.x, 2.0)", "C1111"),
        ("half s, c;", "sincos(a.x, s, c)", "C1113"), ("float s; half c;", "sincos(a.x, s, c)", "C1113"),
        ("const float s = 1; float c;", "sincos(a.x, s, c)", "C1112"), ("float s;", "sincos(a.x, s, 1.0)", "C1111"),
        ("half e;", "modf(a.x, e)", "C1113"), ("const float e = 1;", "modf(a.x, e)", "C1112"), ("", "modf(a.x, 2.0)", "C1111"),
        ("float4 v = a;", "frexp(a.xy, v.xx)", "C1111"), ("float4 v = a;", "modf(a.xy, v.yy)", "C1111"),
        ("float4 v = a;", "sincos(a.xy, v.xy, v.zz)", "C1111"), ("float4 v = a;", "write(v.xx)", "C1111"),
        ("float4 v = a;", "write(v.xyy.xy)", "C1111"), ("float4 v = a;", "frexp(a.xy, v.xy.xx)", "C1111"))
] + [
    (f"{code} writes a component twice", f"float4 v = a; {code}; return v;", "error", BOTH)
    for code in ("v.xx = a.xy", "v.yzy += a.xyz", "v.xyy.xy = a.xy")
]


def main():
    if len(sys.argv) != 2:
        print("usage: math_functions_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="math_functions_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for name, body, want, stages in CASES:
            for stage in stages:
                semantic = "COLOR" if stage == "fp" else "POSITION"
                own, _, code = body.rpartition("|")
                cg.write_text(f"{HELPERS}{own}\nfloat4 main(float4 a : TEXCOORD0) : {semantic} {{ {code} }}\n", encoding="ascii")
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
                            got = fp_eval.evaluate(out.read_bytes(), {"TEX0": list(INPUT)}, extra_ops=FP_OPS)
                    except (fp_eval.Unmodelled, fp_eval.UndefinedValue, vp_eval.UndefinedValue) as exc:
                        problem = f"{type(exc).__name__}: {exc}"
                if problem is None and not isinstance(want, str) and (not got or None in got or
                                        not all(g == w or abs(g - w) <= 1e-3 * max(1, abs(w)) for g, w in zip(got, want))):
                    problem = f"got={got} want={want}"
                if problem:
                    failed += 1
                    print(f"FAIL {stage} {name}: {problem}", file=sys.stderr)
                else:
                    passed += 1
    print(f"math-functions: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
