"""Uniform structs copied as a whole, and braces for structs with arrays.

P w = h[1]; and S t = g; (S with an array member) were refused, and so was a
brace list or a constructor for a struct with an array.  Each program is compiled
next to one that names every member, and the code has to be the same.
"""
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SCOPE = """struct P{float4 p;float2 r;};struct S{float4 q[2];float k;};struct N{P i;float4 q[2];};
struct H{half4 c;fixed2 f;int n;};struct A{float x;P m[2];};
uniform S g;uniform P h[2];uniform N n;uniform H d[2];uniform S gs[2];uniform float4 u;
"""
USE = "return w.p+w.r.xyxy;"
MEMBERS = "P w;w.p=h[%s].p;w.r=h[%s].r;"
ONE, ZERO = MEMBERS % (1, 1), MEMBERS % (0, 0)
BOTH = "P z[2];z[0].p=h[0].p;z[0].r=h[0].r;z[1].p=h[1].p;z[1].r=h[1].r;"
WHOLE = "S t;t.q[0]=g.q[0];t.q[1]=g.q[1];t.k=g.k;"
LAST = "S t;t.q[0]=gs[1].q[0];t.q[1]=gs[1].q[1];t.k=gs[1].k;"
NESTED = "N t;t.i.p=n.i.p;t.i.r=n.i.r;t.q[0]=n.q[0];t.q[1]=n.q[1];"
SUM = "return t.q[0]+t.q[1].wzyx*t.k;"
ALL = "return t.i.p+t.i.r.xyxy+t.q[0]+t.q[1].wzyx;"
PAIR = "return z[0].p+z[1].p.wzyx+z[0].r.xyxy*z[1].r.xyxy;"
BRACES = "S t;t.q[0]=%s;t.q[1]=%s;t.k=%s;"

# Helper functions, body, the same by members.
PROGRAMS = [
    # An element of an array of uniform structs.
    ("", "P w=h[1];" + USE, ONE + USE),
    ("", "P w;w=h[1];" + USE, ONE + USE),
    ("", "P w=h[0];w=h[1];" + USE, ONE + USE),
    ("", "const int i=1;P w=h[i];" + USE, ONE + USE),
    ("", "int i=0;P w=h[i+1];" + USE, ONE + USE),
    ("", "P w=h[1];w.p.x=a.x;return w.p+h[1].p;", ONE + "w.p.x=a.x;return w.p+h[1].p;"),
    ("", "P w=h[1];P y=w;w.p=a;return w.p+y.p;", ONE + "P y=w;w.p=a;return w.p+y.p;"),
    ("", "P w=h[0];if(a.x>0)w=h[1];" + USE, ZERO + "if(a.x>0){w.p=h[1].p;w.r=h[1].r;}" + USE),
    ("", "P z[2];z[0]=h[1];z[1]=h[0];" + PAIR,
     "P z[2];z[0].p=h[1].p;z[0].r=h[1].r;z[1].p=h[0].p;z[1].r=h[0].r;" + PAIR),
    ("", "P z[2];for(int i=0;i<2;i++)z[i]=h[i];" + PAIR, BOTH + PAIR),
    ("", "P z[2]=h;" + PAIR, BOTH + PAIR),
    ("", "P z[2];z=h;" + PAIR, BOTH + PAIR),
    ("", "P z[2]={h[0],h[1]};" + PAIR, BOTH + PAIR),
    ("", "float4 r=0;for(int i=0;i<2;i++){P w=h[i];r+=w.p*w.r.x;}return r;",
     "float4 r=0;P y;y.p=h[0].p;y.r=h[0].r;r+=y.p*y.r.x;y.p=h[1].p;y.r=h[1].r;r+=y.p*y.r.x;return r;"),
    ("", "H w=d[1];return float4(w.c.xy,w.f)*w.n;", "H w;w.c=d[1].c;w.f=d[1].f;w.n=d[1].n;return float4(w.c.xy,w.f)*w.n;"),
    # A struct with an array.
    ("", "S t=g;" + SUM, WHOLE + SUM),
    ("", "S t;t=g;" + SUM, WHOLE + SUM),
    ("", "S t=g;t.q[0]=a;return t.q[0]+g.q[0];", WHOLE + "t.q[0]=a;return t.q[0]+g.q[0];"),
    ("", "S t=gs[1];" + SUM, LAST + SUM),
    ("", "N t=n;" + ALL, NESTED + ALL),
    ("", "P w=n.i;return w.p+w.r.xyxy;", "return n.i.p+n.i.r.xyxy;"),
    # Through functions.
    ("P G(int i){return h[i];}", "P w=G(1);" + USE, ONE + USE),
    ("P G(){return h[1];}", "P w=G();" + USE, ONE + USE),
    ("S G(){return g;}", "S t=G();" + SUM, WHOLE + SUM),
    ("float4 G(P w){" + USE + "}", "return G(h[1]);", ONE + USE),
    ("float4 G(P w){w.p*=2;" + USE + "}", "return G(h[1])+h[1].p;", ONE + "w.p*=2;return w.p+w.r.xyxy+h[1].p;"),
    ("float4 G(P z[2]){" + PAIR + "}", "return G(h);", BOTH + PAIR),
    ("float4 G(S t){" + SUM + "}", "return G(g);", WHOLE + SUM),
    ("float4 G(S t){t.q[1]=1;" + SUM + "}", "return G(g)+g.q[1];", WHOLE + "t.q[1]=1;return t.q[0]+t.q[1].wzyx*t.k+g.q[1];"),
    ("void G(inout P w){w.p+=1;}", "P w=h[1];G(w);" + USE, ONE + "w.p+=1;" + USE),
    ("void G(out S t){t=g;}", "S t;G(t);" + SUM, WHOLE + SUM),
    # The uniform itself was changed before.
    ("", "g.q[1]=a;S t=g;" + SUM, WHOLE + "t.q[1]=a;" + SUM),
    ("void G(){g.q[1]=2;}", "S t=g;G();return t.q[1]+g.q[1];", WHOLE + "g.q[1]=2;return t.q[1]+g.q[1];"),
    # Braces and constructors.
    ("", "S t={{a,b},2};" + SUM, BRACES % ("a", "b", 2) + SUM),
    ("", "S t={{a,b.x},u.y};" + SUM, BRACES % ("a", "b.x", "u.y") + SUM),
    ("", "float4 y[2]={a,b};S t={y,2};y[0]=0;" + SUM, BRACES % ("a", "b", 2) + SUM),
    ("", "float4 y[2]={a,b};S t=S(y,2);" + SUM, BRACES % ("a", "b", 2) + SUM),
    ("", "float4 y[2]={a,b};S t;t=S(y,2);" + SUM, BRACES % ("a", "b", 2) + SUM),
    ("", "S o={{b,a},1};S t={o.q,3};" + SUM, BRACES % ("b", "a", 3) + SUM),
    ("", "S t={{a,b},2};t=S(t.q,t.q[1].x);" + SUM, BRACES % ("a", "b", "b.x") + SUM),
    ("", "N t={{a,b.xy},{u,b}};" + ALL, "N t;t.i.p=a;t.i.r=b.xy;t.q[0]=u;t.q[1]=b;" + ALL),
    ("", "S z[2]={{{a,b},2},{{u,a},3}};return z[1].q[0]*z[0].k+z[0].q[1]*z[1].k+z[1].q[1];", 
     "S z[2];z[0].q[0]=a;z[0].q[1]=b;z[0].k=2;z[1].q[0]=u;z[1].q[1]=a;z[1].k=3;"
     "return z[1].q[0]*z[0].k+z[0].q[1]*z[1].k+z[1].q[1];"),
    # One member into a variable that is already declared.
    ("", "float4 x;x=h[1].p;return x;", "return h[1].p;"),
    ("", "float4 x;x=n.i.p;return x;", "return n.i.p;"),
    ("", "float4 x;x=g.k;return x;", "return g.k;"),
    ("", "float4 x=a;if(a.x>0)x=n.i.p;return x;", "float4 x=a;if(a.x>0)x=n.i.p*1.0;return x;"),
    ("", "float3 x;x=n.i.p;return x.xyzz;", "return n.i.p.xyzz;"),
    ("", "float2 x;x=n.i.r;return x.xyxy;", "return n.i.r.xyxy;"),
    ("", "half4 x;x=n.i.p;return x;", "half4 x=n.i.p;return x;"),
    # An array member written in one function and read in another.
    ("void G(float4 a){g.q[1]=a;}", "G(a);return g.q[1];", "return a;"),
    ("void G(float4 a){g.q[1]=a;}", "G(a);return g.q[0];", "return g.q[0];"),
    ("void G(float4 a){g.q[1]=a;}", "return g.q[1];", "return g.q[1];"),
    ("void G(float4 a){g.q[1]=a;}", "float4 x=g.q[1];G(a);return g.q[1]+x;", "return a+g.q[1];"),
    ("void G(float4 a){g.q[1]=a;}", "G(a);G(b);return g.q[1]+g.q[0];", "return b+g.q[0];"),
    ("void G(float4 a){g.q[1]=a;}", "if(b.x>0)G(a);return g.q[1];", "float4 x=g.q[1];if(b.x>0)x=a;return x;"),
    ("float4 G(float4 a){g.q[1]=a;return g.q[1];}", "return G(a);", "return a;"),
    ("float4 G(){return g.q[1];}", "g.q[1]=a;return G();", "return a;"),
    ("float4 G(){return g.q[0];}", "g.q[1]=a;return G();", "return g.q[0];"),
    ("float4 G(){return g.q[1];}", "float4 x=G();g.q[1]=a;return G()+x;", "return a+g.q[1];"),
    ("void G(float4 a){g.q[1]=a;}float4 K(){return g.q[1];}", "G(a);return K();", "return a;"),
    ("void G(float4 a){S g;g.q[0]=a;g.q[1]=a;g.k=1;}", "G(a);return g.q[1];", "return g.q[1];"),
    ("float4 G(float4 q[2]){return q[1];}", "g.q[1]=a;return G(g.q);", "return a;"),
    ("float4 G(float4 q[2]){return q[0];}", "g.q[1]=a;return G(g.q);", "return g.q[0];"),
    ("float4 G(float4 q[2]){return q[0]+q[1];}", "S g;g.q[0]=b;g.q[1]=a;return G(g.q);", "return b+a;"),
    ("float4 G(float4 q[2]){return q[0]+q[1];}", "n.q[0]=a;n.i.p=b;return G(n.q)+n.i.p;", "return a+n.q[1]+b;"),
]
# A message and exit status 1, never a program.
REFUSED = [
    "S t={{a,b,a},2};return t.q[1];",
    "S t={{a},2};return t.q[1];",
    "float4 y[3]={a,b,a};S t={y,2};return t.q[1];",
    "float2 y[2]={a.xy,b.xy};S t={y,2};return t.q[1];",
    "P w=h[2];return w.p;",
    "P w=h[-1];return w.p;",
    "gs[1].q[1]=a;return gs[1].q[1];",
]


def run(compiler, stage, helper, body):
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text("%s%s\nfloat4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):%s{%s}\n" % (
            SCOPE, helper, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
        done = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                              capture_output=True, text=True, timeout=30)
        return done.returncode, output.read_bytes() if output.exists() else None, done.stderr


def job(item):
    compiler, stage, helper, body, members = item
    whole, single = run(compiler, stage, helper, body), run(compiler, stage, "", members)
    if single[0] or single[1] is None:
        return "the program by members: " + single[2][-150:]
    if whole[0] or whole[1] is None:
        return whole[2][-150:].strip()
    return None if whole[1] == single[1] else "different"


def main():
    compiler = sys.argv[1]
    jobs = [(compiler, stage, *program) for program in PROGRAMS for stage in ("vp", "fp")]
    with ThreadPoolExecutor(2) as pool:
        failures = ["%s %s %s: %s" % (*item[1:4], problem) for item, problem in zip(jobs, pool.map(job, jobs)) if problem]
    for body in REFUSED:
        for stage in ("vp", "fp"):
            jobs.append(body)
            status, blob, message = run(compiler, stage, "", body)
            if status != 1 or blob is not None or "error:" not in message:
                failures.append("%s %s: want a refusal, exit %d: %s" % (stage, body, status, message[-100:]))
    for failure in failures[:40]:
        print("FAIL " + failure)
    print("struct-uniform-copy: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
