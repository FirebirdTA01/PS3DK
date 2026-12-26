"""Stores to single elements of a matrix: m[1].y, m[1].zx, m._m01, m._12_21.

They were refused, and so was filling a new matrix element by element.  Random
sequences of stores are followed here and the values that the program computes are
compared with the result; "it compiles" would not show a store that is lost.
"""
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

NAMES, LANES = "abuv", "xyzw"
INPUTS = {name: [1.0 + 4 * i + k for k in range(4)] for i, name in enumerate(NAMES)}
SOURCES = {"%s.%s" % (name, LANES[k]): INPUTS[name][k] for name in NAMES for k in range(4)}
M = "float2x2 m=float2x2(a.x,a.y,a.z,a.w);"
R = "return float4(m[0],m[1]);"
HELPERS = ("void S(out float o,float x){o=x*2;}void I(inout float2 o){o=o+1;}"
           "void P(inout float2x2 m){m._m01=m[1][0]*2;m[1].x=9;}struct T{float2x2 m;float s;};\n")
# a=1..4, b=5..8, u=9..12, v=13..16
WRITTEN = [
    (M + "m._m01+=b.x;" + R, [1, 7, 3, 4]),
    (M + "m[1].x*=b.x;m._22-=1;" + R, [1, 2, 15, 3]),
    (M + "m[0].xy=m[0].yx;" + R, [2, 1, 3, 4]),
    (M + "m._m01_m10=m._m10_m01;" + R, [1, 3, 2, 4]),
    (M + "m._m00=m._m11=b.x;" + R, [5, 2, 3, 5]),
    (M + "if(a.x>0)m._m01=b.x;" + R, [1, 5, 3, 4]),
    (M + "if(a.x>2)m[0].y=b.x;else m[1].y=b.y;" + R, [1, 2, 3, 6]),
    (M + "for(int k=0;k<2;k++)m[k].x=b.x+k;" + R, [5, 2, 6, 4]),
    (M + "for(int k=0;k<2;k++)m._m11+=b.x;" + R, [1, 2, 3, 14]),
    # A component of the selected elements; such a write must not get lost.
    (M + "m._m00_m01.x=b.x;" + R, [5, 2, 3, 4]),
    (M + "m._m00_m11_m10.zx=b.xy;" + R, [6, 2, 5, 4]),
    (M + "m._m00_m11[1]=b.x;" + R, [1, 2, 3, 5]),
    (M + "m[0].yx.x=b.x;" + R, [1, 5, 3, 4]),
    (M + "m._m00_m01.x+=b.x;m._m10_m01.y++;" + R, [6, 3, 3, 4]),
    (M + "S(m._m00_m11.y,b.x);" + R, [1, 2, 3, 10]),
    (M + "I(m._m00_m11_m10.zx);" + R, [2, 2, 4, 4]),
    (M + "S(m._m01,b.x);" + R, [1, 10, 3, 4]),
    (M + "S(m[1].x,b.x);" + R, [1, 2, 10, 4]),
    (M + "I(m._m01_m10);" + R, [1, 3, 4, 4]),
    (M + "P(m);" + R, [1, 6, 9, 4]),
    ("T t;t.m=float2x2(a.x,a.y,a.z,a.w);t.m._m01=b.x;t.m[1].x=b.y;return float4(t.m[0],t.m[1]);", [1, 5, 6, 4]),
    ("float2x2 q[2];q[0]=float2x2(a.x,a.y,a.z,a.w);q[1]=q[0];q[1]._m01=b.x;return float4(q[1][0],q[0][0]);", [1, 5, 1, 2]),
    ("float2x2 m;m._m00=a.x;m._m01=a.y;m._m10=a.z;m._m11=a.w;" + R, [1, 2, 3, 4]),
    ("float2x2 m;m[0].y=a.x;m[0].x=a.y;return float4(m[0],0,1);", [2, 1, 0, 1]),
    # A new matrix gives back what was stored before the rest is written.
    ("float2x2 m;m._m00=a.x;m._m01=m._m00*2;m._m10=m._m01+1;m._m11=m[1][0];" + R, [1, 2, 3, 3]),
    ("float2x2 m;m[0].x=1;m[0].y=m[0].x+1;m[1].x=m[0][1];m[1].y=4;" + R, [1, 2, 2, 4]),
    ("float2x2 m;m[0].x=a.x;m[1].x=m[0].x;return float4(m[0].x,m[1].x,0,1);", [1, 1, 0, 1]),
    ("float2x2 m;m[1].x=3;float2x2 n=m;n[1].y=4;return float4(n[1],0,1);", [3, 4, 0, 1]),
    ("float2x2 m;m._m00_m01=int2(5,3);bool c=a.x>0;m[1].x=c;return float4(m._m00_m01/2,m[1].x/2,1);", [2.5, 1.5, 0.5, 1]),
    ("float2x2 m;int2 i=(int2)b.xy;m[1].yx=i;return float4(m._m11/2,m[1][0]/4,0,1);", [2.5, 1.5, 0, 1]),
    ("float2x2 m;m._m00_m11=a.xy;return float4(m._m11_m00,0,1);", [2, 1, 0, 1]),
    ("float2x2 m;int i=(int)b.x;m[0].x=i;m[0].y=2;return float4(m[0].x/2,m[0][0]/2,m._m00/2,m[0].yx.y);", [2.5, 2.5, 2.5, 5]),
    # Branches while the matrix is not completely written.
    ("float2x2 m;if(a.x>0)m[0]=a.xy;else m[0]=b.xy;m[1]=a.zw;" + R, [1, 2, 3, 4]),
    ("float2x2 m;m._m00=a.x;if(a.x>2)m._m01=a.y;else m._m01=b.y;m[1]=a.zw;" + R, [1, 6, 3, 4]),
    ("float2x2 m;if(a.x>0){if(a.y>5)m._m00=1;else m._m00=2;m._m01=3;}else m[0]=b.xy;m[1]=m[0].yx;" + R, [2, 3, 3, 2]),
    ("float2x2 m;for(int i=0;i<2;i++){if(a.x>i)m[i].x=a.x;else m[i].x=b.x;m[i].y=i;}" + R, [1, 0, 5, 1]),
    ("float4x4 m=float4x4(a,b,u,v);m._m30_m31_m32=float3(1,2,3);return mul(float4(0,0,0,1),m);", [1, 2, 3, 16]),
]
# Exit 1 and a message.
REFUSED = [M + "m._m00_m00=a.xy;" + R, M + "m[0].xx=a.xy;" + R, M + "m._m22=1;" + R, "const " + M + "m._m00=1;" + R]


def random_program(rng, branches=False):
    rows, cols = rng.choice([(2, 2), (3, 3), (4, 4), (2, 3), (3, 2), (3, 4), (4, 3), (2, 4)])
    kept, code = {}, []
    everywhere = [(r, c) for r in range(rows) for c in range(cols)]
    filled = rng.random() < 0.6
    if filled:
        kept = {place: rng.choice(list(SOURCES)) for place in everywhere}
        code.append("float%dx%d m=float%dx%d(%s);" % (rows, cols, rows, cols, ",".join(kept[p] for p in everywhere)))
    else:
        code.append("float%dx%d m;" % (rows, cols))

    def store(places, target):
        values = [rng.choice(list(SOURCES)) for _ in places]
        right = values[0] if len(places) == 1 else "float%d(%s)" % (len(places), ",".join(values))
        if filled and len(places) == 1 and rng.random() < 0.25:
            other = rng.choice(everywhere)
            right, values = "m[%d][%d]" % other, [kept[other]]
        if branches and rng.random() < 0.5:
            # Both arms write the same elements; a.x is 1.
            others = [rng.choice(list(SOURCES)) for _ in places]
            second = others[0] if len(places) == 1 else "float%d(%s)" % (len(places), ",".join(others))
            taken = rng.random() < 0.5
            code.append("if(a.x>%d){%s=%s;}else{%s=%s;}" % (0 if taken else 2, target, right, target, second))
            values = values if taken else others
        else:
            code.append("%s=%s;" % (target, right))
        kept.update(zip(places, values))

    def selector(places):
        one = rng.random() < 0.5
        return "m." + "".join("_%d%d" % (r + 1, c + 1) if one else "_m%d%d" % (r, c) for r, c in places)

    for _ in range(rng.randint(1, 7)):
        row, count, kind = rng.randrange(rows), rng.randint(1, cols), rng.randrange(3)
        lanes = rng.sample(range(cols), count)
        if kind == 0:
            store([(row, lanes[0])], "m[%d][%d]" % (row, lanes[0]))
        elif kind == 1:
            store([(row, c) for c in lanes], "m[%d].%s" % (row, "".join(rng.choice([LANES, "rgba"])[lanes[0]] if count == 1
                                                                         else LANES[c] for c in lanes)))
        else:
            places = rng.sample(everywhere, rng.randint(1, min(4, len(everywhere))))
            target = selector(places)
            if rng.random() < 0.3:
                part = rng.sample(range(len(places)), rng.randint(1, len(places)))
                places, target = [places[i] for i in part], target + "." + "".join(LANES[i] for i in part)
            store(places, target)
    for place in everywhere:
        if place not in kept:
            store([place], rng.choice(["m[%d][%d]" % place, selector([place]), "m[%d].%s" % (place[0], LANES[place[1]])]))
    read = [rng.choice(everywhere) for _ in range(4)]
    return ("".join(code) + "return float4(%s);" % ",".join("m[%d][%d]" % p for p in read),
            [SOURCES[kept[p]] for p in read])


def run(compiler, stage, body):
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text("%sfloat4 main(%s):%s{%s}\n" % (
            HELPERS, ",".join("float4 %s:TEXCOORD%d" % (n, i) for i, n in enumerate(NAMES)),
            "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
        done = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                              capture_output=True, text=True, timeout=30)
        return done.returncode, output.read_bytes() if output.exists() else None, done.stderr


def job(item):
    compiler, stage, body, want = item
    status, blob, message = run(compiler, stage, body)
    if want is None:
        refused = status == 1 and blob is None and ("error:" in message or "refusing" in message)
        return None if refused else "want a refusal, exit %d: %s" % (status, message[-100:])
    if status or blob is None:
        return "exit %d: %s" % (status, message.strip()[-120:])
    if stage == "fp":
        got = list(fp_eval.evaluate(blob, {"TEX%d" % i: INPUTS[n] for i, n in enumerate(NAMES)}))
    else:
        got = list(vp.evaluate(blob, {}, inputs={8 + i: INPUTS[n] for i, n in enumerate(NAMES)}, binary32=True,
                               predication=True, indexed_constants=True)[0])
    right = len(got) == 4 and all(abs(g - w) <= 1e-5 for g, w in zip(got, want))
    return None if right else "%s, want %s" % (got, want)


def main():
    rng = random.Random(20261226)
    # An element that only one arm writes: zero on the other path of a fragment
    # program, refused in a vertex program, both as for any other variable.
    one_arm = "float2x2 m;if(a.x>2)m._m00=a.x;m._m01=2;return float4(m[0],0,1);"
    programs = WRITTEN + [(body, None) for body in REFUSED] + [random_program(rng) for _ in range(150)]
    programs += [random_program(rng, True) for _ in range(100)]
    jobs = [(sys.argv[1], stage, *program) for program in programs for stage in ("vp", "fp")]
    jobs += [(sys.argv[1], "fp", one_arm, [0, 2, 0, 1]), (sys.argv[1], "vp", one_arm, None)]
    with ThreadPoolExecutor(2) as pool:
        failures = ["%s %s: %s" % (*item[1:3], problem) for item, problem in zip(jobs, pool.map(job, jobs)) if problem]
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("matrix-element-store: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
