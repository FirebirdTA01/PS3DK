"""A member of a file-scope uniform struct has the width of its type.

length(s.q) read three components of the float4 s.q without a message, and
float4(s.v, 0, 1) was refused.  A struct parameter always had its widths, and the
established compiler gives the same code for both (84 of 84 measured), so each
expression is compiled both ways and the code compared.
"""
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

STRUCT = "struct S{float x;float2 v;float3 w;float4 q;};"
EXPRESSIONS = [
    'float4(length(s.v),0,0,1)',
    'float4(dot(s.v,s.v),0,0,1)',
    'float4(normalize(s.v).x,0,0,1)',
    'float4(normalize(s.v).yx,0,1)',
    'float4(any(s.v),0,0,1)',
    'float4(max(s.v,0).x,0,0,1)',
    'float4(s.v.x,s.v.y,0,1)',
    'a*length(s.v*2)',
    'float4(length(s.w),0,0,1)',
    'float4(dot(s.w,s.w),0,0,1)',
    'float4(normalize(s.w).x,0,0,1)',
    'float4(normalize(s.w).yx,0,1)',
    'float4(any(s.w),0,0,1)',
    'float4(max(s.w,0).x,0,0,1)',
    'float4(s.w.x,s.w.y,0,1)',
    'a*length(s.w*2)',
    'float4(length(s.q),0,0,1)',
    'float4(dot(s.q,s.q),0,0,1)',
    'float4(normalize(s.q).x,0,0,1)',
    'float4(normalize(s.q).yx,0,1)',
    'float4(any(s.q),0,0,1)',
    'float4(max(s.q,0).x,0,0,1)',
    'float4(s.q.x,s.q.y,0,1)',
    'a*length(s.q*2)',
    'float4(s.v,0,1)',
    'float4(s.v,s.v)',
    'float4(s.w,1)',
    's.q',
    'float4(s.x,s.x,0,1)',
    'a*s.x',
    'float4(s.v.yx,s.v)',
    'float4(dot(s.x,s.x),0,0,1)',
    'float4(s.x*a.x,0,0,1)',
    'float4(float2(s.x),0,1)',
    'float4(dot(s.v,a.xy),0,0,1)',
    'float4(dot(s.q,a),0,0,1)',
    'float4(reflect(s.w,a.xyz),1)',
    'float4(lerp(s.v,a.xy,s.x),0,1)',
    'float4(distance(s.q,a),0,0,1)',
    'float4(cross(s.w,a.xyz),1)',
    'float4((true?s.x:s.v),0,1)',
    'float4(length(true?s.x:s.q),0,0,1)',
]


def build(compiler, stage, source):
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text(source, encoding="utf-8")
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        return None if run.returncode or not output.exists() else output.read_bytes()


def code(blob):
    size, offset = (int.from_bytes(blob[k:k + 4], "big") for k in (24, 28))
    assert 0 < size and offset + size <= len(blob), "no program in the container"
    return blob[offset:offset + size]


def job(item):
    compiler, stage, expression = item
    out = "COLOR" if stage == "fp" else "POSITION"
    pair = [build(compiler, stage, "%s%s\nfloat4 main(float4 a:TEXCOORD0%s):%s{return %s;}\n" % (
        STRUCT, scope, parameter, out, expression)) for scope, parameter in ((" uniform S s;", ""), ("", ",uniform S s"))]
    if None in pair:
        return "refused (file scope: %s, parameter: %s)" % tuple(blob is None for blob in pair)
    return None if code(pair[0]) == code(pair[1]) else "different code"


def main():
    jobs = [(sys.argv[1], stage, expression) for expression in EXPRESSIONS for stage in ("vp", "fp")]
    with ThreadPoolExecutor(2) as pool:
        failures = ["%s %s: %s" % (*item[1:], problem) for item, problem in zip(jobs, pool.map(job, jobs)) if problem]
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("file-scope-struct-width: %d pairs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
