"""Local arrays of arrays and copies of whole arrays (local-nested-array).

Measured on the established compiler, in both stages:
* every index of `q[i][j]` may be an expression with a constant value, also
  one that counts (`q[i++][0]`), and an array may have three dimensions;
* `r = s;`, `q[0] = q[1];` and `float r[2] = s;` copy the elements.

Before this, a computed outer index and a third dimension were refused, and an
assignment to a whole array was lost without a message.

Every accepted program is evaluated with several inputs.
"""
import argparse
import contextlib
import io
import subprocess
import tempfile
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

INPUTS = [[1.0, 2.0, 3.0, 4.0], [5.0, 0.5, -2.0, 1.0]]
Q = "float q[2][2]={{1,2},{3,4}};"
T = "float q[2][2][2]={{{1,2},{3,4}},{{5,6},{7,8}}};"
P = "float r[2]={a.x,2};float s[2]={3,a.w};"
ALL = "return float4(q[0][0],q[0][1],q[1][0],q[1][1]);"
BOTH = "return float4(r[0],r[1],s[0],s[1]);"
ROW = "float h(float r[2]){return r[0]*10+r[1];}"
U = "uniform float4 u[2]={{1,2,3,4},{5,6,7,8}};"
UNIFORM = [11, 14, 17, 20]
ROW_I = "float f(int i,float r[2]){return r[0]*10+r[1];}"
S = "struct S{float m[2];float n;};"
# name, declarations, body, value from the input
FIRST, SECOND = [1.0, 2.0, 3.0, 4.0], [5.0, 6.0, 7.0, 8.0]
ACCEPTED = [
    ("sum", "", Q + "int i=1;return float4(q[i-1][0],q[2-1][0],q[i-1][i],q[i][i-1]);", lambda a: [1, 3, 2, 3]),
    ("write", "", Q + "int i=1;q[i-1][0]=a.x;q[i][i]+=a.y;" + ALL, lambda a: [a[0], 2, 3, 4 + a[1]]),
    ("step", "", Q + "int i=0;float r=q[i++][0];return float4(r,q[i][0],i,4);", lambda a: [1, 3, 1, 4]),
    ("step in a write", "", Q + "int i=0;q[i++][0]=9;return float4(q[0][0],q[1][0],i,4);", lambda a: [9, 3, 1, 4]),
    ("step in a sum", "", Q + "int i=0;q[i++][1]+=9;return float4(q[0][1],q[1][1],i,4);", lambda a: [11, 4, 1, 4]),
    ("two steps", "", Q + "int i=0;q[i++][i++]=9;return float4(q[0][0],q[0][1],q[1][0],i);", lambda a: [1, 9, 3, 2]),
    ("element steps", "", Q + "int i=1;float r=q[i][0]++;return float4(r,q[1][0],i,4);", lambda a: [3, 4, 1, 4]),
    ("float index", "", Q + "float f=1;return float4(q[f][0],q[0][f],3,4);", lambda a: [3, 2, 3, 4]),
    ("while", "", Q + "int i=0;float r=0;while(i<2){r+=q[i][1-i];i++;}return float4(r,2,3,4);", lambda a: [5, 2, 3, 4]),
    ("out argument", "void o(out float x){x=7;}", Q + "int i=1;o(q[i-1][1]);" + ALL, lambda a: [1, 7, 3, 4]),
    ("inout argument", "void o(inout float x){x+=7;}", Q + "int i=1;o(q[i-1][1]);" + ALL, lambda a: [1, 9, 3, 4]),
    ("in a helper", "float h(int i){" + Q + "return q[i+1][0];}", "return float4(h(0),h(-1),3,4);", lambda a: [3, 1, 3, 4]),
    ("same name in a block", "", Q + "float r=0;{float q[2][2]={{5,6},{7,8}};int i=1;r=q[i-1][1];}int i=1;"
     "return float4(r,q[i-1][1],3,4);", lambda a: [6, 2, 3, 4]),
    ("components", "", "float2 q[2][2]={{{1,2},{3,4}},{{5,6},{7,8}}};int i=1;"
     "return float4(q[i-1][1].y,q[i][0][i-1],q[1][1]);", lambda a: [4, 5, 7, 8]),
    ("matrices", "", "float2x2 q[2][2]={{float2x2(1,2,3,4),float2x2(5,6,7,8)},{float2x2(9,10,11,12),"
     "float2x2(13,14,15,16)}};int i=1;q[i-1][1][1]=a.xy;return float4(q[i][0][0],q[0][i][1]);",
     lambda a: [9, 10, a[0], a[1]]),
    ("run-time if", "", Q + "int i=1;if(a.x>2)q[i][0]=9;else q[i-1][1]=8;" + ALL,
     lambda a: [1, 2, 9, 4] if a[0] > 2 else [1, 8, 3, 4]),
    ("no outer size", "", "float q[][2]={{1,2},{3,4}};int i=1;return float4(q[i-1][1],q[i][0],3,4);",
     lambda a: [2, 3, 3, 4]),
    ("three dimensions", "", T + "return float4(q[0][0][1],q[0][1][0],q[1][0][0],q[1][1][1]);", lambda a: [2, 3, 5, 8]),
    ("three dimensions, assigned", "", "float q[2][2][2];for(int i=0;i<2;i++)for(int j=0;j<2;j++)for(int k=0;k<2;k++)"
     "q[i][j][k]=a[i]*10+j*2+k;return float4(q[0][0][1],q[0][1][0],q[1][0][0],q[1][1][1]);",
     lambda a: [a[0] * 10 + 1, a[0] * 10 + 2, a[1] * 10, a[1] * 10 + 3]),
    ("computed row as an argument", ROW, Q + "int i=1;return float4(h(q[i-1]),h(q[2-1]),3,4);", lambda a: [12, 34, 3, 4]),
    # The index of a row belongs to the caller, after all arguments.
    ("row index hidden by a parameter", ROW_I, Q + "int i=1;return float4(f(0,q[1-i]),f(0,q[i]),3,4);",
     lambda a: [12, 34, 3, 4]),
    ("row index changed by an argument", ROW_I, Q + "int i=0;return float4(f(i++,q[i]),2,i,4);",
     lambda a: [34, 2, 1, 4]),
    ("row by a helper's parameter", "float h(int i){" + Q + "float s[2]={6,7};q[i-1]=s;return q[0][0]*10+q[1][1];}",
     "return float4(h(1),h(2),3,4);", lambda a: [64, 17, 3, 4]),
    ("element by a helper's parameter", ROW + "float g(int i){" + Q + "q[i][0]=9;q[i-1][1]+=5;return h(q[0])*100+h(q[1]);}",
     "return float4(g(1),2,3,4);", lambda a: [17 * 100 + 94, 2, 3, 4]),
    ("rows of arrays named as parameters", "float h(float q[2],float r[2]){return q[0]*10+r[0];}",
     Q + "int i=1;return float4(h(q[i],q[1-i]),h(q[1-i],q[i]),3,4);", lambda a: [31, 13, 3, 4]),
    # Copies.
    ("copy", "", P + "r=s;" + BOTH, lambda a: [3, a[3], 3, a[3]]),
    ("copy, then writes", "", P + "r=s;s[0]=9;r[1]=8;" + BOTH, lambda a: [3, 8, 9, a[3]]),
    ("copy to itself", "", P + "r=r;" + BOTH, lambda a: [a[0], 2, 3, a[3]]),
    ("exchange", "", P + "float t[2]=r;r=s;s=t;" + BOTH, lambda a: [3, a[3], a[0], 2]),
    ("initializer", "", P + "const float t[2]=s;s[0]=9;return float4(t[0],t[1],r[0],4);", lambda a: [3, a[3], a[0], 4]),
    ("vectors", "", "float4 r[2]={a,a*2};float4 s[2]={a*3,a*4};r=s;return r[0]+r[1];", lambda a: [7 * x for x in a]),
    ("matrices copied", "", "float2x2 r[2]={float2x2(a),float2x2(1,2,3,4)};float2x2 s[2]={float2x2(5,6,7,8),"
     "float2x2(a*2)};r=s;return float4(r[0][0],r[1][1]);", lambda a: [5, 6, a[2] * 2, a[3] * 2]),
    ("element without a value", "", "float r[2]={1,2};float s[2];s[0]=5;r=s;return float4(r[0],2,3,4);",
     lambda a: [5, 2, 3, 4]),
    ("from a constant", "static const float k[2]={5,6};", P + "r=k;" + BOTH, lambda a: [5, 6, 3, a[3]]),
    ("to a static", "static float g[2];float h(){return g[0]*10+g[1];}", P + "g=s;return float4(h(),2,3,4);",
     lambda a: [30 + a[3], 2, 3, 4]),
    ("to a member", S, "S x;x.n=1;float s[2]={a.x,2};x.m=s;s[0]=7;return float4(x.m[0],x.m[1],s[0],x.n);",
     lambda a: [a[0], 2, 7, 1]),
    ("from a member", S, "S x;x.n=1;x.m[0]=5;x.m[1]=6;float s[2];s=x.m;return float4(s[0],s[1],3,4);",
     lambda a: [5, 6, 3, 4]),
    ("in a helper, copied", "float h(float p[2]){float q[2];q=p;q[0]+=1;return q[0]*10+p[0];}",
     P + "return float4(h(s),2,3,4);", lambda a: [43, 2, 3, 4]),
    ("to an inout argument", "void h(float p[2],inout float q[2]){q=p;}", P + "h(s,r);" + BOTH,
     lambda a: [3, a[3], 3, a[3]]),
    # A uniform array: its defaults are the values here.
    ("from a uniform", U, "float4 r[2]={a,a};r=u;return r[0]+r[1]*2;", lambda a: UNIFORM),
    ("from a uniform argument", U + "float4 h(float4 p[2]){float4 r[2]=p;return r[0]+r[1]*2;}", "return h(u);",
     lambda a: UNIFORM),
    ("from a uniform argument, assigned", U + "float4 h(float4 p[2],float4 a){float4 r[2]={a,a};r=p;"
     "return r[0]+r[1]*2;}", "return h(u,a);", lambda a: UNIFORM),
    ("from a uniform argument of a caller", U + "float4 g(float4 q[2]){float4 r[2]=q;return r[0]+r[1]*2;}"
     "float4 h(float4 p[2]){return g(p);}", "return h(u);", lambda a: UNIFORM),
    ("from a uniform argument in a run-time if", U + "float4 h(float4 p[2],float4 a){float4 r[2]={a,a*2};"
     "if(a.x>2)r=p;return r[0]+r[1]*2;}", "return h(u,a);", lambda a: UNIFORM if a[0] > 2 else [5 * x for x in a]),
    # Arrays with the uniform's name among the parameters.
    ("from a uniform next to a parameter of its name", U + "float4 h(float4 p[2],float4 u[2],float4 a){float4 t[2]=p;"
     "return t[0]+t[1]*2;}", "float4 r[2]={a,a*3};return h(u,r,a);", lambda a: UNIFORM),
    ("from a uniform after a parameter of its name", U + "float4 h(float4 u[2],float4 p[2],float4 a){float4 t[2]=p;"
     "return t[0]+t[1]*2;}", "float4 r[2]={a,a*3};return h(r,u,a);", lambda a: UNIFORM),
    # A nested helper that writes to its own parameter of the same name.
    ("nested helper with the name", U + "float4 g(float4 p){p+=1;return p;}float4 h(float4 p[2],float4 a){return g(a)+p[0];}",
     "return h(u,a);", lambda a: [x + 1 + y for x, y in zip(a, FIRST)]),
    ("nested helper with the name, scalar", U + "float g(float p){p++;p=p*2;return p;}float4 h(float4 p[2],float4 a)"
     "{return g(a.x)+p[1];}", "return h(u,a);", lambda a: [2 * (a[0] + 1) + y for y in SECOND]),
    ("nested helper with the name, run-time if", U + "float4 g(float4 p){if(p.x>2)p=p*3;return p;}"
     "float4 h(float4 p[2],float4 a){return g(a)+p[0];}", "return h(u,a);",
     lambda a: [(3 * x if a[0] > 2 else x) + y for x, y in zip(a, FIRST)]),
    ("nested helper with the name, local array", U + "float4 g(float4 p[2]){p[0]+=1;return p[0]+p[1];}"
     "float4 h(float4 p[2],float4 a){float4 r[2]={a,a*2};return g(r)+p[0];}", "return h(u,a);",
     lambda a: [3 * x + 1 + y for x, y in zip(a, FIRST)]),
    # The helper writes to the global array: the parameter keeps the uniform's.
    ("uniform written in the helper", U + "float4 h(float4 p[2],float4 a){u[0]=a*10;return p[0]+p[1]*2+u[0];}",
     "return h(u,a);", lambda a: [x + 10 * y for x, y in zip(UNIFORM, a)]),
    ("elements next to a parameter of its name", U + "float4 h(float4 u[2],float4 p[2]){return p[0]+p[1]*2+u[0];}",
     "float4 r[2]={a,a*3};return h(r,u);", lambda a: [x + y for x, y in zip(UNIFORM, a)]),
    ("in a run-time if", "", P + "if(a.x>2)r=s;" + BOTH,
     lambda a: [3, a[3], 3, a[3]] if a[0] > 2 else [a[0], 2, 3, a[3]]),
    ("in a loop", "", P + "for(int i=0;i<2;i++){r=s;s[0]+=1;}" + BOTH, lambda a: [4, a[3], 5, a[3]]),
    ("rows", "", Q + "float r[2]={a.x,9};q[1]=r;r=q[0];return float4(q[1][0],q[1][1],r[0],r[1]);",
     lambda a: [a[0], 9, 1, 2]),
    ("row to row", "", Q + "int i=1;q[i-1]=q[i];" + ALL, lambda a: [3, 4, 3, 4]),
    ("array of arrays", "", Q + "float p[2][2];p=q;q[0][0]=9;return float4(p[0][0],p[0][1],p[1][0],q[0][0]);",
     lambda a: [1, 2, 3, 9]),
    ("array of arrays, initializer", "", Q + "float p[2][2]=q;p[0][0]=9;return float4(p[0][0],p[0][1],p[1][0],q[0][0]);",
     lambda a: [9, 2, 3, 1]),
]
# Writes to a parameter that is given a uniform array: they change the parameter
# and not the uniform.  name, statement, p[0] and p[1] after it.
WRITES = [
    ("copy", "p=r;", lambda a, first=FIRST, second=SECOND: (a, [2 * x for x in a])),
    ("element", "p[0]=a;", lambda a, first=FIRST, second=SECOND: (a, second)),
    ("sum", "p[1]+=a;", lambda a, first=FIRST, second=SECOND: (first, [x + y for x, y in zip(second, a)])),
    ("component", "p[1].y=a.x;", lambda a, first=FIRST, second=SECOND: (first, [second[0], a[0], second[2], second[3]])),
    ("step", "p[0].x++;", lambda a, first=FIRST, second=SECOND: ([first[0] + 1] + first[1:], second)),
    ("variable index", "int i=1;p[i]=a;", lambda a, first=FIRST, second=SECOND: (first, a)),
    ("loop", "for(int i=0;i<2;i++)p[i]=a*(i+1);", lambda a, first=FIRST, second=SECOND: (a, [2 * x for x in a])),
    ("run-time if", "if(a.x>2)p[0]=a;", lambda a, first=FIRST, second=SECOND: (a if a[0] > 2 else first, second)),
    ("copy in a run-time if", "if(a.x>2)p=r;", lambda a, first=FIRST, second=SECOND:
     (a, [2 * x for x in a]) if a[0] > 2 else (first, second)),
    ("out argument", "o(p[0]);", lambda a, first=FIRST, second=SECOND: ([7] * 4, second)),
    ("inout argument", "io(p[1]);", lambda a, first=FIRST, second=SECOND: (first, [x + 1 for x in second])),
    ("inout array argument", "ia(p);", lambda a, first=FIRST, second=SECOND: ([9] * 4, second)),
]
HELPERS = "void o(out float4 x){x=7;}void io(inout float4 x){x+=1;}void ia(inout float4 x[2]){x[0]=9;}"
for _name, _write, _after in WRITES:
    _helper = "float4 h(float4 p[2],float4 a){float4 r[2]={a,a*2};%sreturn p[0]+p[1]*2;}" % _write
    ACCEPTED += [
        ("write to a parameter: " + _name, U + HELPERS + _helper, "return h(u,a);",
         lambda a, after=_after: [x + 2 * y for x, y in zip(*after(a))]),
        ("write to a parameter, uniform kept: " + _name, U + HELPERS + _helper, "return h(u,a)+u[0];",
         lambda a, after=_after: [x + 2 * y + z for x, y, z in zip(*after(a), FIRST)]),
        # Two calls after the write; an entry uniform, which is given values below.
        ("write, then two calls: " + _name, U + HELPERS + "float4 k(float4 x[2]){return x[0]+x[1]*2;}"
         "float4 f(float4 z[2]){return k(z);}" + _helper.replace("return p[0]+p[1]*2;", "return f(p);"), "return h(u,a);",
         lambda a, after=_after: [x + 2 * y for x, y in zip(*after(a))]),
        ("write to a forwarded parameter: " + _name, U + HELPERS + _helper + "float4 g(float4 q[2],float4 a)"
         "{return h(q,a)+q[0];}", "return g(u,a);",
         lambda a, after=_after: [x + 2 * y + z for x, y, z in zip(*after(a), FIRST)]),
    ]
# A store that never runs, or a read only: a run-time index still reads the
# uniform.  Vertex programs only, as fragment programs have no such index.
RUNTIME_INDEX = [
    ("modf reads the parameter", "float4 h(float4 p[2],float4 a){float4 w;float4 s=modf(p[0],w);return p[(int)a.w]+s;}"),
    ("sincos reads the parameter", "float4 h(float4 p[2],float4 a){float4 s,c;sincos(p[0],s,c);return p[(int)a.w]+s*0;}"),
    ("dead branch", "float4 h(float4 p[2],float4 a){if(false)p[0]=a;return p[(int)a.w];}"),
    ("loop without a turn", "float4 h(float4 p[2],float4 a){for(int i=0;i<0;i++)p[i]=a;return p[(int)a.w];}"),
    ("store after the read", "float4 h(float4 p[2],float4 a){float4 r=p[(int)a.w];p[0]=a;return r+p[0]*0;}"),
    ("false parameter", "float4 k(float4 p[2],float4 a,bool b){if(b)p[0]=a;return p[(int)a.w];}"
     "float4 h(float4 p[2],float4 a){return k(p,a,false);}"),
    ("forwarded before the store", "float4 k(float4 p[2],float4 a){return p[(int)a.w];}"
     "float4 h(float4 p[2],float4 a){float4 r=k(p,a);p[0]=a;return r+p[0]*0;}"),
]
REFUSED = [
    ("outer bound", "", Q + "int i=1;return float4(q[i+1][0],2,3,4);", "array index out of bounds"),
    ("inner bound", "", Q + "int i=1;return float4(q[0][i+1],2,3,4);", "array index out of bounds"),
    ("run-time index", "", Q + "return float4(q[(int)a.x][0],2,3,4);", ""),
    ("run-time index in a write", "", Q + "q[(int)a.x][0]=9;" + ALL, ""),
    ("three dimensions, row used", ROW, T + "return float4(h(q[0][1]),2,3,4);", "more than two dimensions"),
    ("copy of other sizes", "", "float r[2]={1,2};float s[3]={3,4,5};r=s;" + BOTH, ""),
    ("copy of another type", "", "float r[2]={1,2};int s[2]={3,4};r=s;" + BOTH, ""),
    ("copy of another width", "", "float r[2]={1,2};float2 s[2]={a.xy,a.zw};r=s;return float4(r[0],r[1],3,4);", ""),
    ("copy past the end", "", Q + "q[0]=q[2];" + ALL, ""),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    failures, programs = [], 0
    with contextlib.redirect_stdout(io.StringIO()):
        assert fp_eval.self_test()
        vp.predication_selftest()
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"
        for stage in ("fp", "vp"):
            for name, before, body, wanted in ACCEPTED + REFUSED:
                programs += 1
                src.write_text("%s\nfloat4 main(float4 a:TEXCOORD0):%s{%s}\n"
                               % (before, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
                output.unlink(missing_ok=True)
                run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                      str(src)], capture_output=True, text=True, timeout=30)
                text = (run.stdout + run.stderr).strip()[-300:]
                if isinstance(wanted, str):
                    if run.returncode != 1 or output.exists() or wanted not in run.stdout + run.stderr:
                        failures.append("%s refusal %s: exit code %d: %s" % (stage, name, run.returncode, text))
                    continue
                if run.returncode or not output.exists():
                    failures.append("%s %s: refused: %s" % (stage, name, text))
                    continue
                blob = output.read_bytes()
                for a in INPUTS:
                    if stage == "fp":
                        actual = fp_eval.evaluate(blob, {"TEX0": a})
                    else:
                        actual = vp.evaluate(blob, {}, inputs={8: a}, binary32=True, predication=True).get(0)
                    if list(actual) != wanted(a):
                        failures.append("%s %s: %s gives %s, expected %s" % (stage, name, a, list(actual), wanted(a)))
        for name, before in RUNTIME_INDEX:
            programs += 1
            src.write_text(U + before + "\nfloat4 main(float4 a:TEXCOORD0):POSITION{return h(u,a);}\n", encoding="utf-8")
            output.unlink(missing_ok=True)
            run = subprocess.run([args.compiler, "-p", "sce_vp_rsx", "--emit-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            if run.returncode or not output.exists():
                failures.append("run-time index, %s: refused: %s" % (name, (run.stdout + run.stderr).strip()[-300:]))
                continue
            for row, wanted in enumerate((FIRST, SECOND)):
                actual = vp.evaluate(output.read_bytes(), {}, inputs={8: [9.0, 9.0, 9.0, float(row)]}, binary32=True,
                                     predication=True, indexed_constants=True).get(0)
                if list(actual) != wanted:
                    failures.append("run-time index, %s: row %d gives %s" % (name, row, list(actual)))
        # The same with a uniform parameter of main.
        for name, write, after in WRITES:
            for calls, end in (("one", "k(p)"), ("two", "f(p)"), ("three", "g(p)")):
                for stage in ("fp", "vp"):
                    programs += 1
                    title = "%s entry uniform, %s, %s calls" % (stage, name, calls)
                    src.write_text(HELPERS + "float4 k(float4 x[2]){return x[0]+x[1]*2;}float4 f(float4 z[2]){return k(z);}"
                                   "float4 g(float4 y[2]){return f(y);}float4 h(float4 p[2],float4 a)"
                                   "{float4 r[2]={a,a*2};%sreturn %s;}\n"
                                   "float4 main(float4 a:TEXCOORD0,uniform float4 v[2]):%s{return h(v,a);}\n"
                                   % (write, end, "COLOR" if stage == "fp" else "POSITION"), encoding="utf-8")
                    output.unlink(missing_ok=True)
                    run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                          str(src)], capture_output=True, text=True, timeout=30)
                    if run.returncode or not output.exists():
                        failures.append("%s: refused: %s" % (title, (run.stdout + run.stderr).strip()[-300:]))
                        continue
                    for a in INPUTS:
                        # Fragment uniforms are zero here.
                        start = ([0.0] * 4,) * 2 if stage == "fp" else (FIRST, SECOND)
                        values = after(a, *start)
                        wanted = [x + 2 * y for x, y in zip(*values)]
                        if stage == "fp":
                            actual = fp_eval.evaluate(output.read_bytes(), {"TEX0": a})
                        else:
                            actual = vp.evaluate(output.read_bytes(), {"v[0]": FIRST, "v[1]": SECOND}, inputs={8: a},
                                                 binary32=True, predication=True).get(0)
                        if list(actual) != wanted:
                            failures.append("%s: %s gives %s, expected %s" % (title, a, list(actual), wanted))
        # Each function of the chain writes to its parameter.
        chain = ("float4 g(float4 x[2]){x[1]+=1;return x[0]+x[1]*2;}float4 f(float4 z[2]){z[0]*=2;return g(z)+z[1];}"
                 "float4 h(float4 p[2],float4 a){p[0]=a;return f(p)+p[0];}")
        # After a write, a run-time index has no register to read from.
        changed = ("float4 g(float4 x[2],float4 a){return x[(int)a.w];}float4 f(float4 z[2],float4 a){return g(z,a);}"
                   "float4 h(float4 p[2],float4 a){p[0]=a;return f(p,a);}")
        for title, helpers in (("a write in each function", chain), ("run-time index after a write", changed)):
            programs += 1
            src.write_text(helpers + "\nfloat4 main(float4 a:TEXCOORD0,uniform float4 v[2]):POSITION{return h(v,a);}\n",
                           encoding="utf-8")
            output.unlink(missing_ok=True)
            run = subprocess.run([args.compiler, "-p", "sce_vp_rsx", "--emit-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            text = run.stdout + run.stderr
            if helpers == changed:
                if run.returncode != 1 or output.exists() or "constant index" not in text:
                    failures.append("%s: exit code %d: %s" % (title, run.returncode, text.strip()[-300:]))
                continue
            if run.returncode or not output.exists():
                failures.append("%s: refused: %s" % (title, text.strip()[-300:]))
                continue
            for a in INPUTS:
                actual = vp.evaluate(output.read_bytes(), {"v[0]": FIRST, "v[1]": SECOND}, inputs={8: a},
                                     binary32=True, predication=True).get(0)
                wanted = [2 * x + 2 * (y + 1) + y + x for x, y in zip(a, SECOND)]
                if list(actual) != wanted:
                    failures.append("%s: %s gives %s, expected %s" % (title, a, list(actual), wanted))
    for failure in failures:
        print("FAIL " + failure)
    print("local-nested-array: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
