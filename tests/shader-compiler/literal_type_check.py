"""The type of whole numbers and of float literals without a suffix.

Measured on the established compiler: next to a fixed or a half such a literal
takes that type before the operation, so h * 0.1 is h * 0.1h.  It is so too for
an operation on literals and for a ?: that chooses between them, but not for
the arguments of a builtin.  Two constants of a multiplication and an addition
share one block, so h * 0.1 + 0.3 is one MAD, and h * h * 2 is one MUL.
"""
import argparse
import struct
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

# The overload a call with the expression chooses.  x X fixed, h H half, f u K
# float, i int, C KK half constants, M a macro for 2.0.
TYPES = {
    "fixed": """1.0x|x*1.0|x*i|1.5x*1.0|i?1.0:x|X*1.0|(x=1.0)""",
    "half": """1.0h|h*1.0|h*1|h*i|h+1.0+1.0|h+(1.0+1)|h+(1+1)|h*-1.0|h*(-1.0)|h*(1.0/3.0)|h*(1.0/3)|h/3.0|1.0/h|1.0-h|x*h
x*1.0*h|x*(1.0*h)|1.5h*2.0|1.0?h:1.0|i?h:1.0|i?1.0:h|i?h:x|i?1:h|h*(i?1.0:2.0)|saturate(h)|saturate(h*2.0)
exp2(h)|sign(h)|H*1.0|H*half2(1.0,2.0)|H.x*1.0|H3*1.0|H4*2.0|(h=1.0)|(h*=2.0)|h*KK|h*M|h*C|x*C|h*(h>0.5)
(half)1.0*2.0|h*half(1.0)|h++|h*1e3|h*.5|h*1.""",
    "float": """1.0|1.0f|f*1.0|i*1.0|1.0*i|h*1.0f|h+(1.0+1.0f)|h*(float)1.0|h*(1.0*1.0f)|h*1.0*f|h*f|h*(1.0*f)|1.0*1.0|1.0+1
i?1.0:1|i?1.0:1.0|i?h:f|i?h:1.0f|-1.0|min(h,1.0)|max(1.0,h)|min(x,1.0)|clamp(h,0.0,1.0)|clamp(h,0,1)
lerp(h,1.0,0.5)|lerp(1.0,2.0,h)|pow(h,2.0)|pow(2.0,h)|step(0.5,h)|smoothstep(0.0,1.0,h)|abs(-1.0)|frac(1.5)
min(1.0,2.0)|min(h,1.0f)|min(h,f)|fmod(h,2.0)|h*min(1.0,2.0)|h*abs(-1.0)|h*sqrt(2.0)|H*2.0f
H*float2(1.0,2.0)|H+float2(1,2)|dot(H,float2(1.0,2.0))|dot(H3,1.0)|min(H,1.0)|clamp(H4,0.0,1.0)
lerp(H,X,0.5)|lerp(H,H,0.5)|lerp(H,H,f)|float2(1.0,2.0)|(f=h)|h*K|h*u|h*float(1.0)""",
}
PRELUDE = ("fixed x=a.x;half h=a.y;float f=a.z;int i=(int)a.x;fixed2 X=a.xy;half2 H=a.yz;half3 H3=a.xyz;half4 H4=a;"
           "half q1=0.1h+0.2h;half q2=0.1h*0.3f;half q3=0.1h;half q4=0.7h;"
           "half s1=.1;half s2;s2=.1;half s3=.1f;const half s4=.1;half s5[2]={.1,.1};HM s6;s6.m=.1;half s7;give(s7);"
           "half2 s8=.1;half s9=70000;"
           "half2 v1=float2(2049,2051);half2 v2;v2.yx=float2(2049,2051);half2 v3;v3=float2(2049,2051);"
           "half2 v4=float2(.1,a.y);half2 v5=half2(.1,a.y);"
           "HM w1={.1};HV w2={float2(2049,2051)};half2 w3[2]={float2(1,2),float2(2049,2051)};half2 w4;give(w4);"
           "half w5=float2(2049,2051);float2 w6=a.xy;w6.y=2049;half w7=w6.y;half w8=true?2049.0:1.0;const int k3=3;int i3=(int)a.z;"
           "fixed p1=a.x;p1*=k3;fixed p2=a.x;p2+=(int)3;half p3=a.y;p3*=(int)2049;fixed p4=a.x;p4*=i3;")
GLOBALS = ("struct HM{half m;};half same(half v){return v;}half2 pair(half2 v){return v;}void give(out half v){v=.1;}"
           "struct HV{half2 v;};void give(out half2 v){v=float2(2049,2051);}\n"
           "static const float K=2.0;const half KK=2.0;uniform float u;static const half C=2.0;"
           "static const half KQ=0.3;static const half G1=0.1h+0.2h;static const half2 G2=half2(0.1,0.2)*0.3;\n#define M 2.0\n")
NAMES = ("fixed", "half", "float", "int", "unsigned int", "bool")
OVERLOADS = "".join("float T(%s v){return %d;}" % (t, n) for n, t in enumerate(NAMES, 1)) + "".join(
    "float T(%s%d v){return %d;}" % (t, w, n) for w in (2, 3, 4) for n, t in enumerate(NAMES[:3], 1)) + "\n"
F, INF = 2047 / 1024, float("inf")     # the largest fixed number
VALUES = [  # expression, value with a = 1, 2, 3, 4
    ("0.1x==0.1", 1), ("0.1h==0.1", 1), ("0.1h==0.1f", 0), ("1.9x<2.5", 1), ("2x<1.9995", 0),
    ("1x*(2.0/4.0)", 0.5), ("1x*(3.0-2.5)", 0.5), ("1h*(100000.0/1000.0)", 100), ("true?2.5:1x", 2047 / 1024),
    ("0.5x*3.0*0.5", 0.5), ("(x*=3.0)", 2047 / 1024), ("x*3.0", 2047 / 1024), ("(x*0+0.1x)==0.1", 1),
    ("(h*0+0.1h)==0.1", 1), ("(h*0+0.1h)==0.1f", 0), ("(f*0+0.1)==0.1h", 0), ("(i?h:0.1)*3000", 6000),
    # Whole numbers wrap at 32 bits first; a fixed one stays in range.
    ("x*16777216", F), ("x*(4096*4096)", F), ("x*0xffffffffu", F), ("x*(-3u)", F), ("x*(1-3u)", F), ("x*(1+2u)", F),
    ("x*(7u/2)", F), ("x*(-7/2u)", F), ("x*(-7/2)", -2), ("x*(7%4)", F), ("x*(-7%4)", -2), ("x*(2147483647+1)", -2),
    ("x*(65536*65536)", 0), ("x*(-2147483648)", F), ("x*~0", -1), ("x*(~0u)", F), ("x*(1<<1)", F), ("x*(5&3)", 1),
    ("x*(true?3:1)", F), ("x*(false?3:1)", 1), ("x*(true?3u:1)", F), ("x*(false?1u:-1)", F), ("x*(0?1:-1)", -1),
    ("x*(1?3:1)", F), ("x*(true?3:0.25)", F), ("x*(true?0.25:3)", 0.25), ("x*(2.5>2?3:1)", F), ("x*(3>2?3:1)", F),
    ("x*(1==1u?3:1)", F), ("x*(-1<1u?3:1)", 1), ("x*(true?(1+2):1)", F), ("(true?3:1)*x", F), ("x>(true?3:1)", 0),
    ("h*16777216", INF), ("h*(1.0+16777216)", INF),
    ("h*(-1u)", INF), ("h*(1-3u)", INF), ("h*(true?3:1)", 6), ("h*1e10", INF), ("h*(1/3)", 0),
]
# An operation on half constants rounds its operands and its result to half.
HALF = [
    ("(1.0h+0.00048828125)*4096", 4100), ("(1.0h+0.00048828125h)*4096", 4100), ("(1.0h-0.000244140625h)*8192", 8192),
    ("(0.1h+0.2h)*30000", 9000), ("(1h/3h)*30000", 10000), ("(-(0.1h+0.2h))*30000", -9000), ("(-0.1h-0.2h)*30000", -8992),
    ("(half2(0.1,0.2)+half2(0.3,0.7)).x*30000", 12008), ("(half2(0.1,0.2)/half2(0.3,0.7)).y*30000", 8568),
    ("half(0.1+0.2)*30000", 9000), ("(KQ+KQ)*30000", 18000), ("G1*30000", 9000), ("G2.y*30000", 1800),
    ("q1*30000", 9000), ("q2*30000", 900), ("(1h+2h*0.00048828125h)*4096", 4100), ("(1h/3h)*(1h/3h)*30000", 3332),
    ("(0.1h+0.2h)==0.3h", 1), ("(0.1h+0.2h)==0.3", 1), ("(0.1h+0.2h)<0.3f", 0), ("((0.1h+0.2h)-0.3h)*1e3", 0),
    ("1000h*1000h", INF), ("200h*200h*200h", INF), ("(half2(1000,1)*1000h).x", INF), ("60000h+10000h", 70016),
    ("(q3+=0.2h)*30000", 9000), ("(q3+=1)*4096", 4504), ("(q3*=70000)", 7000), ("(++q3)*30000", 32992),
    ("(q4-=0.2h)*30000", 15016), ("(0.1h+0.1x)*30000", 5988), ("(0.1h*3)*30000", 9000), ("1/(0h/-2h)", INF),
]
# A constant is rounded when a half variable, element, member or parameter gets it.
HALF += [("%s*30000f" % e, 2999.267578125) for e in
         ("s1", "s2", "s3", "s4", "s5[1]", "s6.m", "s7", "s8.y", "same(.1)", "(s1+0f)")]
# A whole number that is known, and a choice between two numbers, next to a fixed.
KNOWN = [("(x*k3)*1000f", 1999.0234375), ("(x+(int)3)*1000f", 2999.0234375), ("(k3*x)*1000f", 1999.0234375), ("(x*(k3+1))*1000f", 1999.0234375),
         ("(h*(int)2049)*1f", 4100), ("(x*(i?3:1))*1000f", 2000), ("(x*(i?3.0:1.0))*1000f", 2000), ("(x+(i?3:1))*1000f", 3000),
         ("(x*(i?-3:1))*1000f", -2000), ("(x*(i?3:(i?2:1)))*1000f", 2000), ("(x*2==(i?3:1))*7000f", 0), ("((x+x)>=(i?3:1))*7000f", 7000),
         ("(X*(i?int2(3,3):int2(1,1))).x*1000f", 2000), ("(i?int2(2049,2051):h).x*1f", 2049), ("(i>5?h:int2(2049,2051)).y*1f", 2051), ("(x*(i?k3:1.0))*1000f", 2000), ("(x*(i?3.0:(int)1))*1000f", 2000), ("(X*(i?3:int2(1,1))).x*1000f", 2000),
         ("p1*1000f", 1999.0234375), ("p2*1000f", 2999.0234375), ("p3*1f", 4100), ("p4*1000f", 3000), ("(x*i3)*1000f", 3000), ("(x*(i3*3))*1000f", 9000)]
HALF += [("s9*1f", 70016), ("half(0.1)*30000f", 2999.267578125), ("((half)0.1)*30000f", 2999.267578125)]
HALF += [("v1.x*1f", 2050), ("v1.y*1f", 2052), ("v2.y*1f", 2050), ("v3.x*1f", 2050), ("pair(float2(2049,2051)).y*1f", 2052),
         ("w1.m*30000f", 2999.267578125), ("w2.v.y*1f", 2052), ("w3[1].y*1f", 2052), ("w3[1].x*1f", 2050), ("w4.x*1f", 2050), ("w5*1f", 2050), ("w7*1f", 2050), ("w8*1f", 2050), ("same(float2(2049,2051))*1f", 2050), ("v4.x*30000f", 3000), ("v5.x*30000f", 2999.267578125)]
# Products above the range of a half: a fragment program calculates them as half.
LARGE = [("h*70000", 140032, 70016), ("h*65504", 131008, 65504), ("h*65520", 131072, 65536)]
CONSTANTS = [  # expression, instructions, constants of the fragment program
    ("h*0.1", 1, [0.0999755859]), ("H.xyxy*0.1", 1, [0.0999755859]), ("h*-0.1", 1, [-0.0999755859]),
    ("h+0.1", 1, [0.0999755859]), ("h/0.3", 1, [3.33279085]), ("h*(1.0/3.0)", 1, [0.333251953]),
    ("h*0.1h", 1, [0.0999755859]), ("x*0.1", 1, [0.099609375]), ("x*1.7", 1, [1.70019531]),
    ("x+3.0", 1, [1.99902344]), ("h*0.1f", 1, [0.1]), ("f*0.1", 1, [0.1]), ("h>0.1", 1, [0.0999755859]),
    # Whole numbers too.
    ("x*3", 1, [1.99902344]), ("x*(1+2)", 1, [1.99902344]), ("x+3", 1, [1.99902344]), ("x*-3", 1, [-2]),
    ("x/3", 1, [0.50024426]), ("x*3u", 1, [1.99902344]), ("x>3", 1, [1.99902344]), ("h*2049", 1, [2050]),
    ("h*(5/2)", 1, [2]), ("x/2.0", 1, [0.50024426]), ("x/2.0f", 1, [0.5]), ("f*3", 1, [3]),
    # A copy of the input and one MAD: both constants in one block.
    ("1.0-h*0.1", 2, [0.0999755859, 1]), ("h*0.1+0.3", 2, [0.0999755859, 0.300048828]),
    ("H4*2.0-1.0", 2, [2, -1]), ("saturate(h*2.0-0.3)", 2, [2, -0.300048828]),
    ("f*0.1+0.3", 2, [0.1, 0.3]), ("f*2.0-0.3", 2, [2, -0.3]),
    # Scales and factors join the operation before them.
    ("h*h*2.0", 1, []), ("(h*h)*0.5h", 1, []), ("saturate(h*h*2.0)", 1, []), ("H4*H4*2.0h", 1, []),
    ("dot(H4,H4)*2.0h", 1, []), ("(h+0.1)*2.0", 1, [0.0999755859]), ("h*0.1*3.0", 1, [0.299926758]),
    ("h*0.1*0.1", 1, [0.00999511778]), ("h*3.0*3.0*3.0", 1, [27]), ("(h*0.1+0.3)*4.0", 2, [0.0999755859, 0.300048828]),
]


def instructions(blob):
    """The number of instructions and the values of the constant blocks."""
    size, start = struct.unpack_from(">II", blob, 24)
    words = [((w & 0xffff) << 16) | (w >> 16) for w in struct.unpack_from(">%dI" % (size // 4), blob, start)]
    count, at, constants = 0, 0, []
    while at + 4 <= len(words):
        word = words[at:at + 4]
        count, at = count + 1, at + 4
        if any((w & 3) == 2 for w in word[1:]):
            constants += struct.unpack(">4f", struct.pack(">4I", *words[at:at + 4]))
            at += 4
        if word[0] & 1:
            break
    return count, constants


def check(compiler, kind, expr, stage, want):
    call = "T(%s)" % expr if kind == "type" else expr
    result = "return float4(%s,1,2,3);" % call if kind != "constants" else "return %s;" % call
    source = "%s%sfloat4 main(float4 a:TEXCOORD0):%s{%s%s}\n" % (
        OVERLOADS, GLOBALS, "COLOR" if stage == "fp" else "POSITION", PRELUDE, result)
    label = "%s %s %s" % (stage, kind, expr)
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text(source, encoding="utf-8")
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        if run.returncode or not output.exists():
            return "%s: refused: %s" % (label, (run.stdout + run.stderr).strip()[-200:])
        blob = output.read_bytes()
    try:
        if kind == "constants":
            count, found = instructions(blob)
            if count != want[0]:
                return "%s: %d instructions, expected %d" % (label, count, want[0])
            near = lambda v: any(abs(v - f) <= abs(v) * 1e-7 for f in found)
            return None if all(near(v) for v in want[1]) else "%s: constants %s, expected %s" % (label, found, want[1])
        a = [1.0, 2.0, 3.0, 4.0]
        got = fp_eval.evaluate(blob, {"TEX0": a})[0] if stage == "fp" else vp.evaluate(
            blob, {}, inputs={8: a}, binary32=True, predication=True, indexed_constants=True)[0][0]
    except Exception as error:
        return "%s: %s: %s" % (label, type(error).__name__, error)
    if kind == "type":
        got = NAMES[int(got) - 1] if got in range(1, len(NAMES) + 1) else got
    return None if got == want else "%s: %s, expected %s" % (label, got, want)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    jobs = [("type", e, stage, t) for t, text in TYPES.items() for e in text.replace("\n", "|").split("|")
            for stage in ("fp", "vp")]
    jobs += [("value", e, stage, v) for e, v in VALUES + HALF + KNOWN for stage in ("fp", "vp")]
    # Beside a run-time int the number is limited to 2 in a fragment program only.
    jobs += [("value", e, stage, v) for e in ("(x*(i?3.0:i3))*1000f", "(x*(i?3:i3))*1000f", "(x*(i>5?i3:3))*1000f")
             for stage, v in (("fp", 2000), ("vp", 3000))]
    jobs += [("value", e, "vp", v) for e, v, _ in LARGE] + [("constants", e, "fp", (1, [c])) for e, _, c in LARGE]
    jobs += [("constants", e, "fp", (n, c)) for e, n, c in CONSTANTS]
    with ThreadPoolExecutor(2) as pool:
        failures = [f for f in pool.map(lambda job: check(args.compiler, *job), jobs) if f]
    for failure in failures:
        print("FAIL " + failure)
    print("literal-type: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
