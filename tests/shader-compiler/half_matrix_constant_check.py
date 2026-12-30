"""Numbers in a half matrix are halves.

Measured on the established compiler, the same in both stages: every constant
that a half matrix is put together from is rounded to half, .1 to .0999755859375
and 2049 to 2050, and a single number fills the matrix.  A vector with a
run-time lane, float2(.1, a.y), keeps the digits of its constants, as it does for
a half2, and so does a whole float matrix.
"""
import math
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

RESULT = "return float4(m[0],m[1]);"     # @ in a body
A = [1.0, 0.5, 0.25, 1.5]
CASES = [  # name, file scope, body, the four lanes
    ('ctor4', '', 'half2x2 m=half2x2(.1,2.7,.3,.1);@', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('brace', '', 'half2x2 m={.1,2.7,.3,.1};@', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('nested', '', 'half2x2 m={{.1,2.7},{.3,.1}};@', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('rows', '', 'half2x2 m=half2x2(float2(.1,2.7),float2(.3,.1));@', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('bracerows', '', 'half2x2 m={float2(.1,2.7),float2(.3,.1)};@', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('vec4', '', 'half2x2 m=half2x2(float4(.1,2.7,.3,.1));@', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('mix', '', 'half2x2 m=half2x2(.1,a.y,2.7,a.x);@', (0.09997559, 0.5, 2.699219, 1)),
    ('bracemix', '', 'half2x2 m={.1,a.y,2.7,a.x};@', (0.09997559, 0.5, 2.699219, 1)),
    ('rowmix', '', 'half2x2 m=half2x2(float2(.1,a.y),float2(2.7,.3));@', (0.1, 0.5, 2.699219, 0.3000488)),
    ('rowstore', '', 'half2x2 m=half2x2(a.x,a.y,a.z,a.x);m[1]=float2(.1,2.7);@', (1, 0.5, 0.09997559, 2.699219)),
    ('rowstorem', '', 'half2x2 m=half2x2(a.x,a.y,a.z,a.x);m[1]=float2(.1,a.y);@', (1, 0.5, 0.1, 0.5)),
    ('floatinit', '', 'half2x2 m=float2x2(.1,2.7,.3,.1);@', (0.1, 2.7, 0.3, 0.1)),
    ('floatasg', '', 'half2x2 m;m=float2x2(.1,2.7,.3,.1);@', (0.1, 2.7, 0.3, 0.1)),
    ('scalarinit', '', 'half2x2 m=.1;@', (0.09997559, 0.09997559, 0.09997559, 0.09997559)),
    ('scalarctor', '', 'half2x2 m=half2x2(.1);@', (0.09997559, 0.09997559, 0.09997559, 0.09997559)),
    ('scalarasg', '', 'half2x2 m;m=.1;@', (0.09997559, 0.09997559, 0.09997559, 0.09997559)),
    ('param', 'float4 f(half2x2 m){@}', 'return f(half2x2(.1,2.7,.3,.1));', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('paramfloat', 'float4 f(half2x2 m){@}', 'return f(float2x2(.1,2.7,.3,.1));', (0.1, 2.7, 0.3, 0.1)),
    ('ret', 'half2x2 f(){return half2x2(.1,2.7,.3,.1);}', 'half2x2 m=f();@', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('retfloat', 'half2x2 f(){return float2x2(.1,2.7,.3,.1);}', 'half2x2 m=f();@', (0.1, 2.7, 0.3, 0.1)),
    ('struct', 'struct S{half2x2 m;};', 'S s;s.m=half2x2(.1,2.7,.3,.1);return float4(s.m[0],s.m[1]);', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('structinit', 'struct S{half2x2 m;};', 'S s={half2x2(.1,2.7,.3,.1)};return float4(s.m[0],s.m[1]);', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('global', 'static const half2x2 G=half2x2(.1,2.7,.3,.1);', 'return float4(G[0],G[1]);', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('globalbrace', 'static const half2x2 G={.1,2.7,.3,.1};', 'return float4(G[0],G[1]);', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('array', '', 'half2x2 m[2]={half2x2(.1,2.7,.3,.1),half2x2(.1,2.7,.3,.1)};return float4(m[1][0],m[0][1]);', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('mul', '', 'half2x2 m=half2x2(.1,2.7,.3,.1);return float4(mul(m,a.xy),mul(a.xy,m));', (1.449585, 0.3500366, 0.25, 2.749207)),
    ('ints', '', 'half2x2 m=half2x2(2049,3,1,2);@', (2050, 3, 1, 2)),
    ('intmix', '', 'half2x2 m=half2x2(2049,a.x,3,a.y);@', (2050, 1, 3, 0.5)),
    ('three', '', 'half3x3 m=half3x3(.1,2.7,.3,.1,.1,.1,.3,.3,2.7);return float4(m[0],m[2].z);', (0.09997559, 2.699219, 0.3000488, 2.699219)),
    ('floatmat', '', 'float2x2 m=float2x2(.1,2.7,.3,.1);@', (0.1, 2.7, 0.3, 0.1)),
    ('numrun', '', 'half2x2 m=a.x;m=a.y;@', (0.5, 0.5, 0.5, 0.5)),
    ('numhalf', '', 'half h=a.y;half2x2 m=h;@', (0.5, 0.5, 0.5, 0.5)),
    ('numint', '', 'int i=(int)a.w;half2x2 m=i;@', (1, 1, 1, 1)),
    ('numbig', '', 'half2x2 m=2049;@', (2050, 2050, 2050, 2050)),
    ('ctorrun', '', 'half2x2 m=half2x2(a.y);@', (0.5, 0.5, 0.5, 0.5)),
    ('ctorint', '', 'half2x2 m=half2x2(2049);@', (2050, 2050, 2050, 2050)),
    ('castnum', '', 'float2x2 m=(half2x2).1;@', (0.09997559, 0.09997559, 0.09997559, 0.09997559)),
    ('castrun', '', 'float2x2 m=(half2x2)a.y;@', (0.5, 0.5, 0.5, 0.5)),
    ('chain', '', 'half2x2 m,n;m=n=.1;@', (0.09997559, 0.09997559, 0.09997559, 0.09997559)),
    ('arraystore', '', 'half2x2 m[2];m[0]=half2x2(.1,2.7,.3,.1);m[1]=m[0];return float4(m[1][0],m[0][1]);', (0.09997559, 2.699219, 0.3000488, 0.09997559)),
    ('rect', '', 'half2x3 m=half2x3(.1,2.7,.3,.1,.1,.3);return float4(m[0],m[1].z);', (0.09997559, 2.699219, 0.3000488, 0.3000488)),
    ('rectrow', '', 'half3x2 m=half3x2(float2(.1,.3),.1,2.7,float2(.3,.3));return float4(m[0],m[2]);', (0.09997559, 0.3000488, 0.3000488, 0.3000488)),
    ('incr', '', 'half h=a.y;half2x2 m=h++;return float4(m[0],m[1].x,h);', (0.5, 0.5, 0.5, 1.5)),
    ('expr', '', 'half2x2 m=half2x2(.1+.2,.1*3,-.1,1.0/3);@', (0.3000488, 0.3000488, -0.09997559, 0.333252)),
]
# Half matrix arithmetic is not there yet: refused, not computed wrongly.
REFUSED = [("compound", "half2x2 m=half2x2(a.x,a.y,a.z,a.x);m*=3;@"), ("bool compound", "half2x2 m=half2x2(a.x,a.y,a.z,a.x);m+=true;@")]


def compile_source(compiler, stage, scope, body):
    source = "%s\nfloat4 main(float4 a:TEXCOORD0):%s{%s}\n" % (
        scope.replace("@", RESULT), "COLOR" if stage == "fp" else "POSITION", body.replace("@", RESULT))
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text(source, encoding="utf-8")
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        return run.returncode, run.stdout + run.stderr, output.read_bytes() if output.exists() else None


def near(got, want):
    return all(math.isclose(g, w, rel_tol=2e-7, abs_tol=1e-9) for g, w in zip(got, want))


def check(job):
    compiler, stage, (name, scope, body, want) = job
    code, text, blob = compile_source(compiler, stage, scope, body)
    if code or blob is None:
        return "%s %s: refused: %s" % (stage, name, text.strip()[-200:])
    got = fp_eval.evaluate(blob, {"TEX0": A}) if stage == "fp" else vp.evaluate(
        blob, {}, inputs={8: A}, binary32=True, predication=True, indexed_constants=True)[0]
    return None if near(got, want) else "%s %s: %s, expected %s" % (stage, name, list(got), want)


def refuse(job):
    compiler, stage, (name, body) = job
    code, text, blob = compile_source(compiler, stage, "", body)
    ok = code == 1 and blob is None and "error" in text
    return None if ok else "%s %s: exit %d, expected a refusal: %s" % (stage, name, code, text[-200:])


def main():
    compiler = sys.argv[1]
    assert near([0.0999755859375], [0.09997559]) and not near([0.1], [0.09997559])
    with ThreadPoolExecutor(2) as pool:
        failures = [f for f in pool.map(check, [(compiler, s, c) for c in CASES for s in ("vp", "fp")]) if f]
        failures += [f for f in pool.map(refuse, [(compiler, s, c) for c in REFUSED for s in ("vp", "fp")]) if f]
    for failure in failures:
        print("FAIL " + failure)
    print("half-matrix-constant: %d programs, %d failures" % (2 * len(CASES) + 2 * len(REFUSED), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
