"""Out and inout arguments of a helper: the order of the copies, and elements.

After the call each output is copied to its argument, left to right, so the
last one remains when two arguments name one variable.  The index of an element
is chosen when its argument is, before the call.  The values are those of the
established compiler in both stages.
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
BOTH = ("fp", "vp")
# (name, helpers, body, value of r)
VALUES = [
    ("one variable twice", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float v = 9; h(v, v); r = v;", 2),
    ("one variable three times", "void h(out float s, out float c, out float d) { s = 1; c = 2; d = 3; }",
     "float v = 9; h(v, v, v); r = v;", 3),
    ("order inside the helper", "void h(out float s, out float c) { c = 2; s = 1; }",
     "float v = 9; h(v, v); r = v;", 2),
    ("inout twice", "void h(inout float s, inout float c) { s+=1; c+=2; }",
     "float v = 10; h(v, v); r = v;", 12),
    ("inout twice, run-time value", "void h(inout float s, inout float c) { s+=1; c+=2; }",
     "float v = a.x; h(v, v); r = v;", 3.5),
    ("out then inout", "void h(out float s, inout float c) { s = 1; c+=2; }",
     "float v = 10; h(v, v); r = v;", 12),
    ("inout then out", "void h(inout float s, out float c) { s+=1; c = 2; }",
     "float v = 10; h(v, v); r = v;", 2),
    ("overlapping components", "void h(out float2 s, out float2 c) { s = float2(1, 2); c = float2(3, 4); }",
     "float3 v = 9; h(v.xy, v.yz); r = v.x*100+v.y*10+v.z;", 134),
    ("vector then its component", "void h(out float4 s, out float c) { s = float4(1, 2, 3, 4); c = 5; }",
     "float4 v = 9; h(v, v.y); r = v.x*100+v.y*10+v.z;", 153),
    ("component then its vector", "void h(out float c, out float4 s) { s = float4(1, 2, 3, 4); c = 5; }",
     "float4 v = 9; h(v.y, v); r = v.x*100+v.y*10+v.z;", 123),
    ("one element twice", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float q[2] = {8, 9}; h(q[0], q[0]); r = q[0]*10+q[1];", 29),
    ("index from the first output", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float v = 0; float q[2] = {8, 9}; h(v, q[(int)v]); r = v*100+q[0]*10+q[1];", 129),
    ("index from the second output", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float v = 0; float q[2] = {8, 9}; h(q[(int)v], v); r = v*100+q[0]*10+q[1];", 219),
    ("through two helpers", "void h(out float s, out float c) { s = 1; c = 2; } void g(out float s, out float c) { h(s, c); }",
     "float v = 9; g(v, v); r = v;", 2),
    ("result into the same variable", "float h(out float s, out float c) { s = 1; c = 2; return 5; }",
     "float v = 9; v = h(v, v); r = v;", 5),
    ("result beside the outputs", "float h(out float s, out float c) { s = 1; c = 2; return 5; }",
     "float v = 9; r = h(v, v)*10+v;", 52),
    ("below a run-time condition", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float v = 9; if(a.x>0)h(v, v); r = v;", 2),
    ("run-time values", "void h(float x, out float s, out float c) { s = x; c = x+1; }",
     "float v = 9; h(a.x, v, v); r = v;", 2.5),
    ("two elements", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float q[3] = {7, 8, 9}; h(q[0], q[2]); r = q[0]*100+q[1]*10+q[2];", 182),
    ("inout elements", "void h(inout float s, inout float c) { s+=1; c+=2; }",
     "float q[3] = {7, 8, 9}; h(q[0], q[2]); r = q[0]*100+q[1]*10+q[2];", 891),
    ("one inout element twice", "void h(inout float s, inout float c) { s+=1; c+=2; }",
     "float q[3] = {7, 8, 9}; h(q[1], q[1]); r = q[0]*100+q[1]*10+q[2];", 809),
    ("index variable", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float q[3] = {7, 8, 9}; int i = 1; h(q[i], q[i+1]); r = q[0]*100+q[1]*10+q[2];", 712),
    ("index counts up after", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float q[3] = {7, 8, 9}; int i = 0; h(q[i++], q[i++]); r = q[0]*100+q[1]*10+q[2]; r+=i*1000;", 2129),
    ("inout index counts up once", "void h(inout float s, inout float c) { s+=1; c+=2; }",
     "float q[3] = {7, 8, 9}; int i = 0; h(q[i++], q[i++]); r = q[0]*100+q[1]*10+q[2]; r+=i*1000;", 2909),
    ("elements in a loop", "void g(out float s, float x) { s = x; }",
     "float q[3] = {7, 8, 9}; for(int i = 0; i<3; i++)g(q[i], i+1); r = q[0]*100+q[1]*10+q[2];", 123),
    ("element chosen by a parameter", "void g(inout float s, float x) { s+=x; } float k(int i) { float q[2] = { 1, 2}; g(q[i], 5); return q[0]*10+q[1]; }",
     "r = k(0)*100+k(1);", 6217),
    ("index written by the first output", "void h(out int s, out float c) { s = 2; c = 5; }",
     "float q[3] = {7, 8, 9}; int i = 0; h(i, q[i]); r = q[0]*100+q[1]*10+q[2]; r+=i*1000;", 2589),
    ("index written by the second output", "void h(out float c, out int s) { s = 2; c = 5; }",
     "float q[3] = {7, 8, 9}; int i = 0; h(q[i], i); r = q[0]*100+q[1]*10+q[2]; r+=i*1000;", 2589),
    ("index after an argument with an effect", "void g(float x, out float s) { s = x; }",
     "float q[3] = {7, 8, 9}; int i = 0; g(i++, q[i]); r = q[0]*100+q[1]*10+q[2]; r+=i*1000;", 1709),
    ("index with an effect before an argument", "void g(out float s, float x) { s = x; }",
     "float q[3] = {7, 8, 9}; int i = 0; g(q[i++], i); r = q[0]*100+q[1]*10+q[2]; r+=i*1000;", 1189),
    ("component by index", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float3 v = float3(7, 8, 9); int i = 1; h(v[i], v[0]); r = v.x*100+v.y*10+v.z;", 219),
    ("component of a swizzle", "void h(out float s, out float c) { s = 1; c = 2; }",
     "float3 v = float3(7, 8, 9); h(v.zyx.x, v.y); r = v.x*100+v.y*10+v.z;", 721),
    ("swizzle of an element", "void h(out float2 s, out float c) { s = float2(1, 2); c = 3; }",
     "float3 q[2] = {float3(7, 8, 9), float3(4, 5, 6)}; int i = 1; h(q[i].zx, q[0].y); r = q[0].y*1000+q[1].x*100+q[1].y*10+q[1].z;", 3251),
    ("matrix row", "void h(out float2 s) { s = float2(1, 2); }",
     "float2x2 m = float2x2(a); int i = 1; h(m[i]); r = m[1].x*10+m[1].y+m[0].x*100;", 162),
    ("matrix element selector", "void h(out float s) { s = 5; }",
     "float2x2 m = float2x2(a); h(m._m00); r = m[0].x;", 5),
    ("component of matrix elements", "void h(out float s, out float c) { s = 5; c = 6; }",
     "float2x2 m = float2x2(a); h(m._m00_m01.x, m._m00_m11.y); r = m[0].x*10+m[1].y;", 56),
    ("member of a member", "struct A{ float x; float y; }; struct S{ A a; }; void h(out float s, out float c) { s = 1; c = 2; }",
     "S s; h(s.a.x, s.a.y); r = s.a.x*10+s.a.y;", 12),
    ("one array twice", "void h(inout float s[2], inout float c[2]) { s[0]+=1; c[1]+=2; }",
     "float q[2] = {8, 9}; h(q, q); r = q[0]*100+q[1];", 811),
    ("array then its element", "void h(inout float s[2], inout float c) { s[0]+=1; s[1]+=1; c+=5; }",
     "float q[2] = {8, 9}; h(q, q[0]); r = q[0]*100+q[1];", 1310),
    ("element then its array", "void h(inout float c, inout float s[2]) { s[0]+=1; s[1]+=1; c+=5; }",
     "float q[2] = {8, 9}; h(q[0], q); r = q[0]*100+q[1];", 910),
    ("int element", "void h(out int s) { s = 5; }",
     "int q[2] = {8, 9}; h(q[1]); r = q[0]*100+q[1];", 805),
    ("static array", "static float q[2] = { 1, 2}; void g(out float s) { s = 5; }",
     "g(q[1]); r = q[0]*10+q[1];", 15),
    ("static array written by the helper", "static float q[2] = { 1, 2}; void g(inout float s) { q[1] = 9; s+=5; }",
     "g(q[1]); r = q[0]*10+q[1];", 17),
    ("element below a run-time condition", "void g(out float s) { s = 5; }",
     "float q[3] = {7, 8, 9}; if(a.x>0)g(q[1]); r = q[0]*100+q[1]*10+q[2];", 759),
    ("outputs of frexp", "void h(float x, out float m, out float e) { m = frexp(x, e); }",
     "float q[3] = {7, 8, 9}; h(6, q[0], q[1]); r = q[0]*100+q[1]*10+q[2];", 114),
    ("element before its component", "void h(out float s) { s = 7; }",
     "float2 q[2] = {float2(1, 2), float2(3, 4)}; int i = 0; h(q[i++][i++]); r = q[0].x*1000+q[0].y*100+q[1].x*10+q[1].y;", 1734),
    ("element of a struct member", "struct S { float q[2]; }; void h(out float s) { s = 7; }",
     "S s; s.q[0] = 1; s.q[1] = 2; int i = 0; h(s.q[i++]); r = s.q[0]*10+s.q[1]+i*100;", 172),
    # The established compiler ignores these two writes.
    ("component of a swizzle by index", "void h(out float s) { s = 7; }", "float4 v = a; h(v.xy[1]); r = v.x*100+v.y;", 157),
    ("component of a turned swizzle by index", "void h(out float s) { s = 7; }", "float4 v = a; h(v.wz[0]); r = v.w*100+v.z;", 703.75),
    # The helper reads and writes its own array parameter.
    ("array parameter with an index from the call", "void h(inout float s[2], int i) { s[i] += 1; s[1 - i] *= 2; }",
     "float q[2] = {8, 9}; h(q, 1); r = q[0]*100+q[1];", 1610),
    ("array parameter counted up", "void h(inout float s[2]) { s[0]++; --s[1]; }",
     "float q[2] = {8, 9}; h(q); r = q[0]*100+q[1];", 908),
    ("array parameter as its own index", "void h(inout int s[2]) { s[s[0]] += 5; }",
     "int q[2] = {1, 9}; h(q); r = q[0]*100+q[1];", 114),
    ("array parameter in a loop", "void h(inout float s[3]) { for (int i = 0; i < 3; i++) s[i] += i; }",
     "float q[3] = {1, 2, 3}; h(q); r = q[0]*100+q[1]*10+q[2];", 135),
    ("in array written by the helper", "float h(float s[2]) { s[0] += 5; return s[0]; }",
     "float q[2] = {8, 9}; r = h(q)*100+q[0];", 1308),
]
ELEMENT = "void h(out float s) { s = 5; }"
# (name, helpers, body, refusal)
REFUSALS = [
    ("run-time index", ELEMENT, "float q[2] = {7, 8}; h(q[(int)a.x]); r = q[0];", "needs a constant index"),
    ("one component twice", "void h(out float2 s) { s = float2(1, 2); }", "float2 v = 3; h(v.xx); r = v.x;", "C1111"),
    ("component of a repeated one", ELEMENT, "float4 v = a; h(v.xx[0]); r = v.x;", "C1111"),
    ("repeated components of an element", ELEMENT, "float4 q[2] = {a, a}; h(q[0].rr[0]); r = q[0].x;", "C1111"),
    ("one matrix element twice", "void h(out float2 s) { s = 5; }", "float2x2 m = float2x2(a); h(m._m00_m00); r = m[0].x;", "C1111"),
    ("a sum", ELEMENT, "float v = 1; h(v + 1); r = v;", "C1111"),
    # The established compiler ignores such a write.
    ("element after the last", ELEMENT, "float q[2] = {7, 8}; h(q[2]); r = q[0];", "member-array-storage"),
]
CASES = [(n, h + "|float r = 0; " + b + " return float4(r, a.x, 0, 1);", w if isinstance(w, str) else [w, 1.5, 0, 1], BOTH)
         for n, h, b, w in VALUES + REFUSALS]


def main():
    if len(sys.argv) != 2:
        print("usage: out_argument_order_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="out_argument_order_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for name, body, want, stages in CASES:
            for stage in stages:
                semantic = "COLOR" if stage == "fp" else "POSITION"
                own, _, code = body.rpartition("|")
                cg.write_text(f"{own}\nfloat4 main(float4 a : TEXCOORD0) : {semantic} {{ {code} }}\n", encoding="ascii")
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
                            got = fp_eval.evaluate(out.read_bytes(), {"TEX0": list(INPUT)})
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
    print(f"out-argument-order: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
