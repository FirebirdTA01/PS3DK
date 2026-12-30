#!/usr/bin/env python3
"""v * c that several adds read: each add takes it as a MAD if the program gains.

uv + d * k and uv - d * k kept every d * k in a register from the first texture read
to the last.  The result must have the same values as without the step, never more
instructions or registers, more bytes only with fewer instructions, and a program with
many such pairs must gain.
A product of halves is rounded before the add and has to stay a product.
"""
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval

HEAD = "float4 main(float4 a:TEXCOORD0,float4 b:TEXCOORD1,uniform sampler2D s:TEXUNIT0,uniform float4 k):COLOR{"
INPUTS = [{"TEX0": [1.1259765625, -1.6259765625, .6875, .5625], "TEX1": [.25, -1.0, .75, 3.0]},
          {"TEX0": [.125, .6875, -.3125, 2.5], "TEX1": [3.0, .1875, 1.5, -.4375]}]
PAIRS = "".join("r+=tex2D(s,a.xy+d*%g)+tex2D(s,a.xy-d*%g);" % (n * .3, n * .3) for n in range(1, 7))
HALF = "half2 h=a.xy,k2=a.zw;"
# body, whether it has to gain
ROWS = [
    ("float2 d=b.xy*b.zw,u=a.xy*a.zw;float4 r=0;" + PAIRS.replace("a.xy", "u") + "return r;", True),
    # Only with one copy of the input for all: with a copy each it is as long as before.
    ("float4 r=0;float2 d=tex2D(s,b.xy).xy;r+=tex2D(s,(b.zw+a.xy)+d*.1875)+tex2D(s,(b.zw+a.xy).yx-d*.1875);"
     "r+=tex2D(s,(-abs(a.wz))+d.yx*.1875)+tex2D(s,(-abs(a.wz)).yx-d.yx*.1875);return r;", True),
    # Shorter, but the copy of the input needs a register more: stays.
    ("float2 d=b.xy*b.zw;float4 r=tex2D(s,a.xy);" + PAIRS + "return r;", False),
    ("float2 d=tex2D(s,b.xy).xy;float4 r=0;" + PAIRS + "return r*.1;", False),
    ("float2 p=a.xy*a.zw;return float4(a.zw+p,a.zw-p);", False),
    ("float p=a.x*1.25;return float4(a.x+p,a.y-p,a.z+p,a.w-p);", False),
    ("float p=a.x*k.x;return float4(a.x+p,a.y-p,a.z+p,a.w-p);", False),
    ("float2 p=a.xy*1.5;return float4(p+p.yx,a.zw-p);", False),
    ("float2 p=b.xy*1.5;return float4(a.xy+p,a.zw-p)*p.x;", False),
    ("float2 p=b.xy*1.5,q=b.zw*.7;return float4(p+q,p-q);", False),
    ("float2 d=b.xy*b.zw,p=d*.3;float4 r=tex2D(s,a.xy+p);d=r.xy;return r+tex2D(s,a.xy-p)+d.xyxy;", False),
    ("float2 d=b.xy,p=d*.3;float4 r=tex2D(s,a.xy+p);for(int i=0;i<40;i++)r=r*.5+b;return r+tex2D(s,a.xy-p);", False),
    ("float2 d=b.xy,p=d*.3;float4 r=0;if(a.x>0)r=tex2D(s,a.xy+p);else r=tex2D(s,a.xy-p);return r;", False),
    (HALF + "half2 p=h*0.6875h;return half4(h+p,k2-p);", False),
    (HALF + "half2 p=h*0.6875h;return half4(h+p,k2-p)+b;", False),
    (HALF + "half2 p=abs(h)*.6875h;return half4(.5h+p,.75h-p);", False),
    (HALF + "half2 p=abs(h)*.6875h;return half4(.5h+p,.75h-p)+b;", False),
]


def build(compiler, directory, body, setting):
    source, out = Path(directory, "s.cg"), Path(directory, "out")
    source.write_text(HEAD + body + "}\n")
    out.unlink(missing_ok=True)
    environment = {n: v for n, v in os.environ.items() if not n.startswith("RSX_")}
    if setting is not None:
        environment["RSX_FP_SPLIT_PRODUCTS"] = setting
    run = subprocess.run([compiler, "-p", "sce_fp_rsx", "--emit-container", str(out), str(source)],
                         capture_output=True, text=True, timeout=60, env=environment)
    if run.returncode or not out.exists():
        raise AssertionError("exit %d: %s" % (run.returncode, run.stderr.strip()[-200:]))
    return out.read_bytes()


def texel(unit, s, t):
    return [s * .5 + .1, t * .25, s - t, s * t]


def cost(blob):
    program = struct.unpack_from(">I", blob, 20)[0]
    instructions = sum(1 for _ in fp_eval.instructions(fp_eval.ucode_words(blob)))
    return instructions, max(2, blob[program + 18]), struct.unpack_from(">I", blob, 24)[0]


def main():
    compiler, failures = sys.argv[1], 0
    with tempfile.TemporaryDirectory() as directory:
        for body, gains in ROWS:
            try:
                before, after = (build(compiler, directory, body, s) for s in ("0", None))
                old, new = cost(before), cost(after)
                if any(n > o for n, o in zip(new[:2], old)) or (new[2] > old[2] and new[0] == old[0]) or (gains and new[0] >= old[0]):
                    raise AssertionError("instructions, registers, bytes %s, before %s" % (new, old))
                if "half" in body and before != after:
                    raise AssertionError("a product of halves was split")
                for inputs in INPUTS:
                    x, y = (list(fp_eval.evaluate(b, inputs, texture=texel)) for b in (before, after))
                    if not all(abs(p - q) <= 1e-5 * max(1, abs(q)) for p, q in zip(x, y)):
                        raise AssertionError("%s, before %s" % (y, x))
            except AssertionError as problem:
                failures += 1
                print("FAIL %s: %s" % (body[:110], problem))
    print("split-product: %d programs, %d failures" % (len(ROWS), failures))
    return failures != 0


if __name__ == "__main__":
    sys.exit(main())
