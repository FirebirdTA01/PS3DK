"""A write to a uniform is kept, whatever its place.

h[1].p.x = a.x; on an element of an array of uniform structs was lost without a
message, and h[1].p = a; was refused.  Each program is compiled next to one that
works on a copy of the uniform, and the code has to be the same.
"""
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SCOPE = """struct P{float4 p;float2 r;float k;};struct S{float4 q[2];float k;};struct R{P i;float k;};
uniform P h[2];uniform S gs[2];uniform R n[2];uniform P s;uniform float4 u;uniform S g;
"""
# Helper functions, body, the same on a copy.
PROGRAMS = [
    # Components of a member of an element: these were lost.
    ("", "h[1].p.x=a.x;return h[1].p;", "float4 x=h[1].p;x.x=a.x;return x;"),
    ("", "h[1].p.xy=a.xy;return h[1].p;", "float4 x=h[1].p;x.xy=a.xy;return x;"),
    ("", "h[1].p.wz=a.xy;return h[1].p;", "float4 x=h[1].p;x.wz=a.xy;return x;"),
    ("", "h[1].p.x+=a.x;return h[1].p;", "float4 x=h[1].p;x.x+=a.x;return x;"),
    ("", "h[1].p.x=a.x;h[1].p.y=h[1].p.x;return h[1].p;", "float4 x=h[1].p;x.x=a.x;x.y=x.x;return x;"),
    ("", "h[1].p.xy=h[1].p.yx;return h[1].p;", "float4 x=h[1].p;x.xy=x.yx;return x;"),
    ("", "n[1].i.p.x=a.x;return n[1].i.p;", "float4 x=n[1].i.p;x.x=a.x;return x;"),
    ("", "const int i=1;h[i].p.x=a.x;return h[1].p;", "float4 x=h[1].p;x.x=a.x;return x;"),
    ("", "if(a.x>0)h[1].p.y=a.x;return h[1].p;", "float4 x=h[1].p;if(a.x>0)x.y=a.x;return x;"),
    ("void G(float4 a){h[1].p.x=a.x;}", "G(a);return h[1].p;", "float4 x=h[1].p;x.x=a.x;return x;"),
    # A local variable with the name of the uniform hides it only for itself.
    ("void G(){h[1].p.y=7;}", "{float4 h=a;G();}return h[1].p;", "float4 x=h[1].p;x.y=7;return x;"),
    ("void G(){h[1].p.y=7;}", "{float4 h=a;if(a.w>0)G();}return h[1].p;",
     "float4 x=h[1].p;if(a.w>0)x.y=7;return x;"),
    ("void J(){h[1].p.y=7;}void G(){float h=1;J();}", "{float4 h=a;G();}return h[1].p;",
     "float4 x=h[1].p;x.y=7;return x;"),
    ("void G(){gs[1].q[1].y=7;}", "{float4 gs=a;G();}return gs[1].q[1];", "float4 x=gs[1].q[1];x.y=7;return x;"),
    # Whole members.
    ("", "h[1].p=a;return h[1].p;", "return a;"),
    ("", "h[1].p=a;return h[0].p;", "return h[0].p;"),
    ("", "h[1].k=a.x;return h[1].k*b;", "return a.x*b;"),
    ("", "h[1].k++;return h[1].k*b;", "float x=h[1].k;x++;return x*b;"),
    ("", "h[1].r=a.xy;return h[1].r.xyxy+h[1].p;", "return a.xyxy+h[1].p;"),
    ("", "h[1].p*=a;return h[1].p;", "return h[1].p*a;"),
    ("", "h[1].p=a;P w=h[1];return w.p+w.r.xyxy;", "return a+h[1].r.xyxy;"),
    ("", "P w=h[1];h[1].p=a;return w.p+h[1].p;", "return h[1].p+a;"),
    ("", "h[1]=h[0];return h[1].p+h[1].r.xyxy;", "return h[0].p+h[0].r.xyxy;"),
    ("", "h[1].p=a;h[0]=h[1];return h[0].p;", "return a;"),
    ("", "P w=h[0];w.p=a;h[1]=w;return h[1].p+h[1].r.xyxy;", "return a+h[0].r.xyxy;"),
    ("", "for(int i=0;i<2;i++)h[i].p*=a;return h[0].p+h[1].p;", "return h[0].p*a+h[1].p*a;"),
    ("", "gs[1].q[1]=a;return gs[1].q[1]+gs[1].q[0];", "return a+gs[1].q[0];"),
    ("", "gs[1].q[1]=a;return gs[0].q[1];", "return gs[0].q[1];"),
    ("", "gs[1].q[1].x=a.x;return gs[1].q[1];", "float4 x=gs[1].q[1];x.x=a.x;return x;"),
    # One path writes, the other has the uniform.
    ("", "if(a.x>0)h[1].p=a;return h[1].p;", "float4 x=h[1].p;if(a.x>0)x=a;return x;"),
    ("", "if(a.x>0)h[1].p=a;else h[1].p=b;return h[1].p;", "float4 x;if(a.x>0)x=a;else x=b;return x;"),
    ("", "if(a.x>0)h[1].p=a;else h[0].p=b;return h[1].p;", "float4 x=h[1].p;if(a.x>0)x=a;return x;"),
    ("", "if(a.x>0){if(a.y>0)h[1].p=a;}return h[1].p;", "float4 x=h[1].p;if(a.x>0){if(a.y>0)x=a;}return x;"),
    ("", "for(int i=0;i<3;i++)if(a[i]>0)h[1].p.x+=a.y;return h[1].p;",
     "float4 x=h[1].p;for(int i=0;i<3;i++)if(a[i]>0)x.x+=a.y;return x;"),
    ("", "if(a.x>0)gs[1].q[1]=a;return gs[1].q[1];", "float4 x=gs[1].q[1];if(a.x>0)x=a;return x;"),
    ("", "if(a.x>0)u=a;return u;", "float4 x=u;if(a.x>0)x=a;return x;"),
    ("", "if(a.x>0)b=u;else u=a;return u+b;", "float4 x=u;if(a.x>0)b=x;else x=a;return x+b;"),
    ("", "if(a.x>0)u.y=a.x;return u;", "float4 x=u;if(a.x>0)x.y=a.x;return x;"),
    ("", "if(a.x>0)s.p=a;return s.p;", "float4 x=s.p;if(a.x>0)x=a;return x;"),
    ("void G(float4 a){if(a.x>0)u=a;}", "G(a);G(b);return u;", "float4 x=u;if(a.x>0)x=a;if(b.x>0)x=b;return x;"),
    ("void G(float4 a){if(a.x>0)s.p=a;}", "G(a);return s.p;", "float4 x=s.p;if(a.x>0)x=a;return x;"),
    ("void G(float4 a){if(a.x>0)h[1].p=a;}", "G(a);return h[1].p;", "float4 x=h[1].p;if(a.x>0)x=a;return x;"),
    # Loops that run.  Carried variables are ordered by name: c is before i, like h.
    ("", "for(int i=0;i<(int)a.w;i++)h[1].p+=b;return h[1].p;", "float4 c=h[1].p;for(int i=0;i<(int)a.w;i++)c+=b;return c;"),
    ("", "for(int i=0;i<(int)a.w;i++)h[1].p.x+=b.x;return h[1].p;",
     "float4 c=h[1].p;for(int i=0;i<(int)a.w;i++)c.x+=b.x;return c;"),
    ("", "for(int i=0;i<(int)a.w;i++){if(i>1)h[1].p*=b;}return h[1].p;",
     "float4 c=h[1].p;for(int i=0;i<(int)a.w;i++){if(i>1)c*=b;}return c;"),
    ("", "for(int i=0;i<(int)a.w;i++)u+=b;return u;", "float4 x=u;for(int i=0;i<(int)a.w;i++)x+=b;return x;"),
    ("", "for(int i=0;i<(int)a.w;i++)s.p+=b;return s.p;", "float4 x=s.p;for(int i=0;i<(int)a.w;i++)x+=b;return x;"),
    ("", "float4 x=s.p;for(int i=0;i<(int)a.w;i++)x+=b;return x;", "float4 x=s.p*1.0;for(int i=0;i<(int)a.w;i++)x+=b;return x;"),
    ("", "float4 x=s.p;for(int i=0;i<(int)a.w;i++)x+=b;return x+s.p;", "float4 x=u;for(int i=0;i<(int)a.w;i++)x+=b;return x+u;"),
    ("", "for(int i=0;i<(int)a.w;i++)u.x+=b.x;return u;", "float4 x=u;for(int i=0;i<(int)a.w;i++)x.x+=b.x;return x;"),
    ("", "u=a;for(int i=0;i<(int)a.w;i++)u+=b;return u;", "float4 x=a;for(int i=0;i<(int)a.w;i++)x+=b;return x;"),
    # Through functions.
    ("void G(float4 a){h[1].p=a;}", "G(a);return h[1].p;", "return a;"),
    ("void G(float4 a){h[1].p=a;}", "return h[1].p;", "return h[1].p;"),
    ("float4 G(){return h[1].p;}", "h[1].p=a;return G();", "return a;"),
    ("float4 G(){return h[1].p;}", "float4 x=G();h[1].p=a;return G()+x;", "return a+h[1].p;"),
    ("void O(out float4 v){v=1;}", "O(h[1].p);return h[1].p+h[0].p;", "float4 x=1;return x+h[0].p;"),
    ("void G(float4 a){P h[2];h[1].p=a;h[0].p=a;}", "G(a);return h[1].p;", "return h[1].p;"),
    ("float4 G(P h){h.p.x=0;return h.p;}", "return G(h[1])+h[1].p;", "float4 x=h[1].p;x.x=0;return x+h[1].p;"),
    ("float4 G(P t){return t.p;}", "h[1].p=a;return G(h[1]);", "return a;"),
    ("float4 G(P t[2]){return t[1].p+t[0].p;}", "h[1].p=a;return G(h);", "return a+h[0].p;"),
    ("", "{P h[2];h[1].p=a;}return h[1].p;", "return h[1].p;"),
]
# A message and exit status 1, never a program.
REFUSED = [
    "int i=(int)a.x;h[i].p.x=a.y;return h[1].p;",
    "int i=(int)a.x;h[i].p=a;return h[1].p;",
    "h[1].p=a;int i=(int)b.x;return h[i].p;",
    "h[1].p=a;int i=(int)b.x;P w=h[i];return w.p;",
    "for(int i=0;i<(int)a.w;i++)gs[1].q[1]+=b;return gs[1].q[1];",
    "for(int i=0;i<(int)a.w;i++)h[i].p+=b;return h[1].p;",
    "h[2].p.x=a.x;return h[1].p;",
    "h[-1].p.x=a.x;return h[1].p;",
]
# An omitted argument writes to the uniform, or to the index, before the struct is
# read.  The right value or a message; the old value came back without one.
OMITTED = [
    ("float F(float n=(g.q[0]=7).x){return n;}float4 J(S t){return t.q[0];}", "return a+(F(),J(g));", "return a+7;"),
    ("float K(){g.q[0]=7;return 1;}float F(float n=K()){return n;}float4 J(S t){return t.q[0];}",
     "return a+(F(),J(g));", "return a+7;"),
    ("float F(float n=(g.q[0]=7).x){return n;}float4 J(S t){return t.q[0];}", "return a+(F(0),F(),J(g));", "return a+7;"),
    ("static int i;float F(int n=(i=1)){return n;}float4 H(P t){return t.p;}", "i=0;return a+(F(),H(h[i]));",
     "return a+h[1].p;"),
]


def run(compiler, stage, helper, body):
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text("%s%s\nfloat4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1):%s{%s}\n" % (
            SCOPE, helper, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
        done = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                              capture_output=True, text=True, timeout=30)
        return done.returncode, output.read_bytes() if output.exists() else None, done.stderr


def code(blob):
    size, offset = (int.from_bytes(blob[at:at + 4], "big") for at in (24, 28))
    assert 0 < size and offset + size <= len(blob), "no program in the container"
    return blob[offset:offset + size]


def job(item):
    compiler, stage, helper, body, copy, *omitted = item
    written, single = run(compiler, stage, helper, body), run(compiler, stage, "", copy)
    if single[0] or single[1] is None:
        return "the program on a copy: " + single[2][-150:]
    if omitted and written[0] == 1 and written[1] is None and "error:" in written[2]:
        return None
    if written[0] or written[1] is None:
        return written[2][-150:].strip()
    return None if code(written[1]) == code(single[1]) else "different"


def main():
    compiler = sys.argv[1]
    jobs = [(compiler, stage, *program) for program in PROGRAMS for stage in ("vp", "fp")]
    jobs += [(compiler, stage, *program, "or refused") for program in OMITTED for stage in ("vp", "fp")]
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
    print("uniform-element-write: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
