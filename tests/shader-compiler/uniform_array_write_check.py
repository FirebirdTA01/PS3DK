"""A program can write to a uniform array parameter of its entry.

q[1] = a was refused for uniform float4 q[3].  The written array starts with the
uniform's elements, so each program is compared with one that copies them into a
local array by hand first: the same code, and the same uniform for every constant.
Most also run with the arrays as members of a uniform struct parameter.
"""
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HELPERS = (
    'float4 H(float4 h[3]){return h[1]+h[2]*2;}'
    'float4 K(float4 h[3]){h[1]=5;return h[1]+h[0];}'
    'float4 F(float4 h[3]){return H(h);}'
    'float4 E(float4 h[3],int k){return h[k];}'
    'void O(out float4 o,float4 b){o=b*2;}'
    'void IO(inout float4 o){o=o*3;}'
    'void AR(inout float4 h[3]){h[2]=h[0]*2;}'
)
COPY = "float4 q[3];%sfloat f[4];%s" % ("".join("q[%d]=p[%d];" % (k, k) for k in range(3)),
                                         "".join("f[%d]=g[%d];" % (k, k) for k in range(4)))
# body, also with a struct
PROGRAMS = [
    ('q[1]=a;return q[1];', True),
    ('q[1]=a;return q[1]+q[0]*2;', True),
    ('q[1]=a;return q[0]+q[2]*3;', True),
    ('q[1].x=a.y;return q[1];', True),
    ('q[1].zw=a.xy;return q[1]+q[2];', True),
    ('f[2]=a.y;return float4(f[2],f[1],f[0],f[3]);', True),
    ('if(a.x>0)q[1]=a;return q[1]+q[0]*2;', True),
    ('if(a.x>0)q[1]=a;else q[2]=a;return q[1]+q[2]*2;', True),
    ('if(a.x>0){q[0]=a;if(a.y>0)q[0]=a*2;}return q[0]+q[1]*2;', True),
    ('float4 u=q[0];q[0]=a;return u+q[0]*2;', True),
    ('for(int k=0;k<3;k++)q[k]*=a;return q[2]+q[0]*2;', True),
    ('for(int k=0;k<3;k++)q[k]=q[2-k]+a;return q[2]+q[0]*2+q[1]*3;', True),
    ('q[1]+=a;return q[1]+q[2]*2;', True),
    ('q[0]=q[1];q[1]=q[2];q[2]=a;return q[0]+q[1]*2+q[2]*3;', True),
    ('float4 r=q[1];q[1]=a;r+=q[1]*2;q[1]=r;return q[1]+q[0]*2;', True),
    ('q[1]=a;return H(q);', True),
    ('float4 r=H(q);q[1]=a;return r+H(q)*2;', True),
    ('q[1]=a;return K(q)+q[1]*2;', True),
    ('q[2]=a;return F(q);', True),
    ('q[2]=a;return E(q,2)+E(q,0)*2;', False),
    ('O(q[1],a);return q[1]+q[0]*2;', True),
    ('IO(q[1]);return q[1]+q[0]*2;', True),
    ('if(a.x>0)q[1]=a;return H(q);', True),
    ('AR(q);return q[2]+q[1]*2;', False),
    ('q[1]=a;float4 c[3]=q;return c[1]+c[0]*2;', True),
    ('float4 c[3]=q;q[1]=a;return c[1]+q[1]*2+q[0]*3;', True),
    ('{float4 q[3];q[0]=a;q[1]=a*2;q[2]=a*3;q[1]+=q[0];a=q[1];}q[2]=a;return q[1]+q[2]*2;', False),
    ('q[1]=a;f[0]=2;return q[1]*f[0]+q[2]*f[1];', True),
    ('f[1]++;return a*f[1]+f[0];', True),
    ('f[3]=f[3]>1?a.x:a.y;return a*f[3]+f[0];', True),
    ('int k=1;q[k]=a;return q[k]+q[k+1]*2;', True),
    ('for(int k=0;k<3;k++){if(a.x>k)q[k]=a;}return q[2]+q[0]*2+q[1]*3;', True),
    ('return q[1]+(q[1]=a);', True),
    ('q[1].xy=q[2].zw;q[1].wz=q[0].xy;return q[1];', True),
]
# Refused by name: exit 1 and a message, never a program.
REFUSED = ["q[(int)a.x]=a;return q[1];", "q[3]=a;return q[1];", "q[1]=a;return q[(int)a.x];"]


def run(compiler, stage, parameters, body, scope=""):
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text("%s%s\nfloat4 main(float4 a:TEXCOORD0,%s):%s{%s}\n" % (
            scope, HELPERS, parameters, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
        done = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                              capture_output=True, text=True, timeout=30)
        return done.returncode, output.read_bytes() if output.exists() else None, done.stderr


def content(result):
    """The code, and register, slot and patched places of every array element."""
    status, blob, message = result
    if status or blob is None:
        return "exit %d: %s" % (status, message[-120:])

    def word(at):
        return int.from_bytes(blob[at:at + 4], "big")
    size, offset = word(24), word(28)
    assert 0 < size and offset + size <= len(blob), "no program in the container"
    elements = {}
    for entry in range(word(16), word(16) + 48 * word(12), 48):
        start = word(entry + 16)
        name = blob[start:blob.index(0, start)].decode()
        name = name.replace("s.", "").replace("p[", "q[").replace("g[", "f[")
        places = word(entry + 24)
        if name[:2] in ("q[", "f["):
            elements[name] = (word(entry + 4), word(entry + 12),
                              [word(places + 4 + 4 * k) for k in range(word(places))] if places else [])
    assert len(elements) == 7, elements
    return blob[offset:offset + size], elements


def job(item):
    compiler, stage, body, with_struct = item
    plain = content(run(compiler, stage, "uniform float4 q[3],uniform float f[4]", body))
    if isinstance(plain, str):
        return plain
    if plain != content(run(compiler, stage, "uniform float4 p[3],uniform float g[4]", COPY + body)):
        return "not like a copied array"
    if with_struct:
        member = re.sub(r"\b([qf])\b(?=\[|\))", r"s.\1", body).replace("=q;", "=s.q;")
        if plain != content(run(compiler, stage, "uniform S s", member, "struct S{float4 q[3];float f[4];};")):
            return "another program with a struct"
    return None


def main():
    compiler = sys.argv[1]
    jobs = [(compiler, stage, *program) for program in PROGRAMS for stage in ("vp", "fp")]
    with ThreadPoolExecutor(2) as pool:
        failures = ["%s %s: %s" % (*item[1:3], problem) for item, problem in zip(jobs, pool.map(job, jobs)) if problem]
    for body in REFUSED:
        for stage in ("vp", "fp"):
            jobs.append(body)
            status, blob, message = run(compiler, stage, "uniform float4 q[3],uniform float f[4]", body)
            if status != 1 or blob is not None or "error:" not in message:
                failures.append("%s %s: want a refusal, exit %d: %s" % (stage, body, status, message[-100:]))
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("uniform-array-write: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
