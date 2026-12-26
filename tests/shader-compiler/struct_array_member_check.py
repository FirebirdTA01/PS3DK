"""An array member of a uniform struct is read like a plain uniform array.

s.q[1], s.i.q[k] and z[1].q[0] were refused, at file scope and in a struct
parameter of the entry.  Each program is compiled twice, with
the struct and with one uniform per member, and the code compared.  The struct's
parameters keep the names of its members, as the established compiler lists them.
"""
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

MEMBERS = (
    'struct S{float x;float4 q[3];float2 v;float f[4];};uniform S s;',
    'uniform float s_x;uniform float4 s_q[3];uniform float2 s_v;uniform float s_f[4];',
    [
        ('', 'return s.q[1];'),
        ('', 'return s.q[0]+s.q[2];'),
        ('', 'return s.q[2]*s.x;'),
        ('', 'return s.q[1].wzyx;'),
        ('', 'return a*s.q[0].w;'),
        ('', 'return float4(s.f[0],s.f[1],s.f[2],s.f[3]);'),
        ('', 'return float4(s.v,s.f[3],s.x);'),
        ('', 'return float4(dot(s.q[1],a),0,0,1);'),
        ('', 'return s.q[1+1];'),
        ('', 'return s.q[2-1]*a;'),
        ('', 'return (a.x>0)?s.q[0]:s.q[2];'),
        ('', 'return s.q[true?1:2];'),
        ('', 'float4 r=0;for(int k=0;k<3;k++)r+=s.q[k];return r;'),
        ('', 'float4 r=0;for(int k=0;k<4;k++)r+=s.f[k]*a;return r;'),
        ('', 'float4 r=a;if(a.x>0)r=s.q[1];return r;'),
        ('', 's.q[1]=a;return s.q[1];'),
        ('', 's.q[1]=a;return s.q[1]+s.q[0];'),
        ('', 's.q[1]=a;return s.q[0];'),
        ('', 's.q[1].x=a.y;return s.q[1];'),
        ('', 's.f[2]=a.y;return float4(s.f[2],s.f[1],0,1);'),
        ('', 'if(a.x>0)s.q[1]=a;return s.q[1];'),
        ('', 'float4 u=s.q[0];s.q[0]=a;return u+s.q[0];'),
        ('', 'for(int k=0;k<3;k++)s.q[k]*=a;return s.q[2];'),
        ('', 'float4 r=s.q[1];s.x=a.x;return r*s.x;'),
        ('', 's.q[1]+=a;return s.q[1];'),
        ('', 'const int k=2;return s.q[k];'),
        ('', 'int k=1;return s.q[k];'),
        ('float4 g(float4 b){return b*s.q[1];}', 'return g(a);'),
        ('float4 g(int k){return s.q[k];}', 'return g(2);'),
        ('', 'float4 c[3]=s.q;return c[1];'),
    ])
NESTED = (
    'struct I{float4 q[2];float x;};struct S{I i;float2 v;};uniform S s;',
    'uniform float4 s_i_q[2];uniform float s_i_x;uniform float2 s_v;',
    [
        ('', 'return s.i.q[1];'),
        ('', 'return s.i.q[0]*s.i.x;'),
        ('', 's.i.q[1]=a;return s.i.q[1]+s.i.q[0];'),
        ('', 'float4 r=0;for(int k=0;k<2;k++)r+=s.i.q[k];return r;'),
    ])
ELEMENTS = (
    'struct S{float4 q[2];float x;};uniform S z[2];',
    'uniform float4 z0_q[2];uniform float z0_x;uniform float4 z1_q[2];uniform float z1_x;',
    [
        ('', 'return z[1].q[0];'),
        ('', 'return z[0].q[1]*z[1].x;'),
    ])

# The same with the struct as a uniform parameter of the entry.
PARAMETERS = [
    ("struct S{float x;float4 q[3];float2 v;float f[4];};", "uniform S s",
     "uniform float s_x,uniform float4 s_q[3],uniform float2 s_v,uniform float s_f[4]", [
        ('', 'return s.q[1];'),
        ('', 'return s.q[0]+s.q[2];'),
        ('', 'return s.q[2]*s.x;'),
        ('', 'return s.q[1].wzyx;'),
        ('', 'return a*s.q[0].w;'),
        ('', 'return float4(s.f[0],s.f[1],s.f[2],s.f[3]);'),
        ('', 'return float4(s.v,s.f[3],s.x);'),
        ('', 'return float4(dot(s.q[1],a),0,0,1);'),
        ('', 'return s.q[1+1];'),
        ('', 'return s.q[2-1]*a;'),
        ('', 'return (a.x>0)?s.q[0]:s.q[2];'),
        ('', 'return s.q[true?1:2];'),
        ('', 'float4 r=0;for(int k=0;k<3;k++)r+=s.q[k];return r;'),
        ('', 'float4 r=0;for(int k=0;k<4;k++)r+=s.f[k]*a;return r;'),
        ('', 'float4 r=a;if(a.x>0)r=s.q[1];return r;'),
        ('', 'float4 r=s.q[1];s.x=a.x;return r*s.x;'),
        ('', 'const int k=2;return s.q[k];'),
        ('', 'int k=1;return s.q[k];'),
        ('float4 g(float4 q[3]){return q[1]+q[2];}', 'return g(s.q);'),
        ('', 'float4 c[3]=s.q;return c[1];'),
    ]),
    ("struct I{float4 q[2];float x;};struct S{I i;float2 v;};", "uniform S s",
     "uniform float4 s_i_q[2],uniform float s_i_x,uniform float2 s_v", [
        ('', 'return s.i.q[1];'),
        ('', 'return s.i.q[0]*s.i.x;'),
        ('', 'float4 r=0;for(int k=0;k<2;k++)r+=s.i.q[k];return r;'),
    ]),
]

# A local struct named like the uniform one ("@") owns its arrays: the code is the
# same as with another name.  A helper given s.q read the uniform's elements.
HELPERS = ("struct S{float x;float4 q[2];};float4 H(float4 h[2]){return h[1];}float4 W(float4 h[2]){h[0]=7;return h[1]+h[0];}"
           "float4 F(float4 h[2]){return H(h);}float4 V(S t){return t.q[1]*t.x;}float4 G(S t){return H(t.q);}")
LOCAL = "S @;@.x=a.z;@.q[0]=a;@.q[1]=2*a;"
HIDDEN = [(helper.replace("LOCAL", LOCAL).replace("USE", use), body.replace("LOCAL", LOCAL).replace("USE", use))
          for use in ("H(@.q)", "W(@.q)", "F(@.q)", "V(@)", "G(@)", "@.q[1]")
          for helper, body in (("", "{LOCALreturn USE;}"), ("float4 P(float4 a){LOCALreturn USE;}", "return P(a);"),
                               ("", "float4 r;{LOCALr=USE;}return r+s.q[1];"))]


def hidden_problem(item):
    compiler, stage, scope, parameter, helper, body = item
    pair = [build(compiler, stage, HELPERS + scope, helper.replace("@", name), body.replace("@", name), parameter)
            for name in ("s", "other")]
    if None in pair:
        return "refused (hiding: %s, other name: %s)" % tuple(blob is None for blob in pair)
    return None if code(pair[0]) == code(pair[1]) else "a hidden name changes the code"


def separate(text):
    text = re.sub(r"\bz\[(\d)\]\.", r"z\1_", text)
    return text.replace("s.i.", "s_i_").replace("s.", "s_")


def run(compiler, stage, scope, helper, body, parameters=""):
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text("%s%s\nfloat4 main(float4 a:TEXCOORD0%s):%s{%s}\n" % (
            scope, helper, parameters and "," + parameters, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
        done = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                              capture_output=True, text=True, timeout=30)
        return done.returncode, output.read_bytes() if output.exists() else None, done.stderr


def build(*program):
    status, blob, _ = run(*program)
    return None if status else blob


def word(blob, at):
    return int.from_bytes(blob[at:at + 4], "big")


def code(blob):
    size, offset = word(blob, 24), word(blob, 28)
    assert 0 < size and offset + size <= len(blob), "no program in the container"
    return blob[offset:offset + size]


def names(blob):
    first = word(blob, 16)
    found = []
    for entry in range(first, first + 48 * word(blob, 12), 48):
        start = word(blob, entry + 16)
        found.append(blob[start:blob.index(0, start)].decode())
    return found


def job(item):
    compiler, stage, scope, plain, helper, body, *parameters = item
    pair = (build(compiler, stage, scope, helper, body, *parameters[:1]),
            build(compiler, stage, plain, separate(helper), separate(body), *parameters[1:]))
    if None in pair:
        return "refused (struct: %s, separate: %s)" % tuple(blob is None for blob in pair)
    if code(pair[0]) != code(pair[1]):
        return "different code"
    if [separate(name) for name in names(pair[0])] != names(pair[1]):
        return "parameters %s" % names(pair[0])
    return None


def main():
    compiler = sys.argv[1]
    jobs = [(compiler, stage, scope, plain, helper, body) for scope, plain, programs in (MEMBERS, NESTED, ELEMENTS)
            for helper, body in programs for stage in ("vp", "fp")]
    jobs += [(compiler, stage, scope, "", helper, body, struct, plain) for scope, struct, plain, programs in PARAMETERS
             for helper, body in programs for stage in ("vp", "fp")]
    with ThreadPoolExecutor(2) as pool:
        failures = ["%s %s %s: %s" % (item[1], " ".join(item[4:7]).strip(), "against separate uniforms", problem)
                    for item, problem in zip(jobs, pool.map(job, jobs)) if problem]
    hidden = [(compiler, stage, scope, parameter, helper, body) for helper, body in HIDDEN for stage in ("vp", "fp")
              for scope, parameter in (("uniform S s;", ""), ("", "uniform S s"))]
    with ThreadPoolExecutor(2) as pool:
        failures += ["%s %s: %s" % (item[1], " ".join(item[2:]), problem)
                     for item, problem in zip(hidden, pool.map(hidden_problem, hidden)) if problem]
    jobs += hidden
    # Not supported yet, or no element: a message, never a program.
    for body in ("return s.q[3];", "return s.q[-1];", "S t=s;return t.q[1];"):
        for stage in ("vp", "fp"):
            jobs.append(body)
            # Exit 1 with a message; a crash is no refusal.
            status, blob, message = run(compiler, stage, MEMBERS[0], "", body)
            if status != 1 or blob is not None or "error:" not in message:
                failures.append("%s %s: want a refusal, exit %d: %s" % (stage, body, status, message[-100:]))
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("struct-array-member: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
