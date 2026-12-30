"""Literals with the suffix x, constants of type fixed, and int(b) of a bool.

Measured on the established compiler, in both stages: `1.5x` is a fixed.  A
constant of that type is clamped to [-2, 2 - 1/1024] and rounded to steps of
1/1024, and so are both operands and the result of + - * / of two such
constants: 1x / 3x is 1 / 1.99902 = 0.5.  fixed with half is a half.
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

A = [1.0, 2.0, 3.0, 4.0]
TOP = 2047 / 1024


def step(count):
    return count / 1024


# expression, value
EXPRESSIONS = [
    ("1x", 1), ("1.5x", 1.5), ("1.5X", 1.5), ("3x", TOP), (".7x", step(717)), ("1e0x", 1), ("1e-1x", step(102)),
    ("1.x", 1), ("010x", TOP), ("99999999999x", TOP), ("2.0x", TOP), ("1.99999x", TOP), ("0.1x", step(102)),
    ("0.0001x", 0), ("0.00048x", 0), ("0.00049x", step(1)), ("-0.0009x", step(-1)), ("-1.0006x", step(-1025)),
    ("-2x", -TOP), ("-1x", -1), ("-(1.5x)", -1.5), ("-0.0x", 0),
    ("1.5x+1", TOP), ("1.5x*2x", TOP), ("1.5x*1.5x", TOP), ("1x/3x", 0.5), ("3x/3", 1), ("-2x-2x", -2),
    ("1.5x+1x-1x", step(1023)), ("0.3x*0.3x", step(92)), ("0.1x*3", step(204)), ("0.0005x+0.0005x", step(2)),
    ("1x/1024", 0.5), ("-1.5x*1.5x", -2), ("1/1.5x", step(683)), ("true+1.5x", TOP), ("1.5x+1u", TOP),
    (".3x/.7x", step(438)), ("0.3x-0.3x", 0), ("1x-2x", step(-1023)), ("1.5x/2", 0.75), ("0x1+1x", TOP),
    ("1.5x+1h", 2.5), ("1.5x+a.x", 2.5), ("1.5x*a.x", 1.5), ("a.x*3x", TOP),
    ("1.5x<1.6x", 1), ("2x==3x", 1), ("1.5x>1.4", 1), ("1.5x+1==2x", 1), ("2x<2", 0), ("3x>1.9999", 0),
    ("(int)1.5x", 1), ("(int)3x", 1), ("(float)3x", TOP), ("half(0.1x)", step(102)), ("(bool)0.0001x", 0),
    ("min(1.5x,3)", 1.5), ("a.x>0?3x:0.0", TOP),
    ("int(a.x>0)", 1), ("(int)(a.x>0)", 1), ("unsigned int(a.x>0)", 1), ("int(a.x>5)*3", 0), ("int(true)", 1),
    ("int(!(a.x>0))", 0), ("int(a.x>0&&a.y>9)", 0), ("-int(a.x>0)", -1), ("int((bool)a.x)", 1), ("int(a.x>0)+1", 2),
    ("int(U)", 1),
    ("2x<=2", 1), ("2x!=2", 0), ("2<2x", 0), ("2x<2u", 0), ("2x<2h", 1), ("2x<2f", 1),
    ("1.00048828x", step(1025)), ("0.00048828124x", step(1)), ("-1.00048828x", step(-1025)),
    ("(fixed)1.00048828", step(1025)), ("(fixed)1.00048828h", step(1025)),
    ("false?1x:3", TOP), ("false?1x:-3", -2), ("a.x<0?1x:3", TOP), ("a.x<0?1x:-3", -2), ("a.x>0?3u:1x", TOP),
    ("a.x>0?3h:1x", 3), ("a.x>0?3f:1x", 3), ("max(1x,3)", 3), ("dot(1.5x,2)", 3),
]
# v is known, its first component from a write of its own.
KNOWN = "fixed2 v=fixed2(1.5,-1.5);v.x+=1h;"
# name, file scope, body, value
PROGRAMS = [
    ("swizzle", "", "return 1.5x.xxxx;", [1.5] * 4),
    ("fixed4", "", "return fixed4(1x,2x,0.1x,.5x);", [1, TOP, step(102), 0.5]),
    ("float4", "", "return float4(1x,2x,0.1x,3);", [1, TOP, step(102), 3]),
    ("variables", "", "float f=3x;float g=0.1x;fixed h=0.1;return float4(f,g,h,3);", [TOP, step(102), step(102), 3]),
    ("static const", "static const fixed k=1.5x+1;static const float f=1.5x*2;static const fixed2 v=-fixed2(-2,1);",
     "return float4(k,f,v);", [TOP, TOP, TOP, -1]),
    ("uniform defaults", "uniform fixed k=1.5x+1;uniform float f=0.1x;uniform fixed2 v=fixed2(1.5,.3)*2;",
     "return float4(k,f,v);", [TOP, step(102), TOP, step(614)]),
    ("vector +", "", "fixed2 v=fixed2(1.5,-1.5);return float4(v+1,2,3);", [TOP, -0.5, 2, 3]),
    ("vector *", "", "fixed2 v=fixed2(1.5,0.3);return float4(v*v,2,3);", [TOP, step(92), 2, 3]),
    ("vector /", "", "fixed2 v=fixed2(1.5,0.3);return float4(v/fixed2(3,0.5),2,3);", [0.75 + step(0), step(614), 2, 3]),
    ("vector * literal", "", "fixed2 v=fixed2(1.5,0.3);return float4(v*1.5x,2,3);", [TOP, step(461), 2, 3]),
    ("negated vector", "", "fixed2 v=fixed2(-2,0.3);return float4(-v,2,3);", [TOP, step(-307), 2, 3]),
    ("++ and --", "", "fixed x=1.5x;x++;fixed y=-1.5;y--;return float4(x,y,2,3);", [TOP, -2, 2, 3]),
    ("+=", "", "fixed x=1.5x;x+=1.5x;float y=1.5x;y+=1.5x;return float4(x,y,2,3);", [TOP, 3, 2, 3]),
    ("arguments", "fixed f(fixed x){return x*2;}", "return float4(f(1.5x),f(1.5),f(3)-1,3);", [TOP, TOP, step(1023), 3]),
    ("overloads", "float f(fixed x){return 1;}float f(half x){return 2;}float f(float x){return 3;}float f(int x){return 4;}",
     "fixed x=a.x*0.5;half h=a.x;return float4(f(1x),f(x+h),f(x+1h),f(x*2));", [1, 2, 2, 1]),
    ("overloads of literals", "float f(fixed x){return 1;}float f(half x){return 2;}float f(float x){return 3;}float f(int x){return 4;}",
     "return float4(f(1.5x),f(1h),f(1.0),f(1));", [1, 2, 3, 4]),
    ("comparisons of a static and a default", "static const float v=2x<2;uniform float u=2x<2;static const bool e=2x==2u;",
     "return float4(v,u,e,2x<2.0f);", [0, 0, 1, 1]),
    ("vector comparison", "", "return float4(fixed2(2x,1x)<2,fixed2(2x,1x)==int2(2,1));", [0, 1, 1, 1]),
    ("vector comparison with int2", "", "return float4(2x<int2(2,3),int2(2,3)>=2x);", [0, 0, 1, 1]),
    ("vector comparison of statics", "static const float2 v=fixed2(2,1)<2;uniform float2 u=fixed2(2,1)==int2(2,1);",
     "return float4(v,u);", [0, 1, 1, 1]),
    ("arms", "", "return float4(false?fixed2(1,1):int2(3,-3),a.xy<1.5?fixed2(1,1):int2(3,-3));", [TOP, -2, 1, -2]),
    ("scalar fixed arm", "", "return float4(false?1x:int2(3,-3),2,3);", [3, -3, 2, 3]),
    ("arms of statics", "static const float2 v=false?fixed2(1,1):int2(3,-3);uniform float2 u=false?1x:int2(3,-3);",
     "return float4(v,u);", [TOP, -2, 3, -3]),
    ("+=1h", "", "fixed v=1.5x;v+=1h;fixed w=1.5x;w*=1.5h;fixed x=1.5x;x+=1.5f;return float4(v,w,x,3);", [TOP, TOP, TOP, 3]),
    ("*=3h", "", "fixed v=.5x;v*=3h;fixed w=1.5x;w-=3f;return float4(v,w,2,3);", [1.5, -1.5, 2, 3]),
    ("/=3h", "", "fixed v=.25x;float r=(v/=3h);return float4(v,r,2,3);", [step(85), step(85), 2, 3]),
    ("+=half2", "", "fixed2 v=fixed2(1.5,-1);v+=half2(1,-2);return float4(v,2,3);", [TOP, -2, 2, 3]),
    ("array element", "", "fixed v[2]={1.5,-1};v[0]+=1h;v[1]*=3f;return float4(v[0],v[1],2,3);", [TOP, -2, 2, 3]),
    ("components", "", "fixed2 v=fixed2(1.5,-1);v.x+=1h;v.y*=3f;return float4(v,2,3);", [TOP, -2, 2, 3]),
    ("two components", "", "fixed3 v=fixed3(1.5,-1,1);v.xy+=half2(1,1);v.yz-=half2(2,4);return float4(v,3);", [TOP, -2, -2, 3]),
    ("scalar += vector", "", "fixed v=1.5x;v+=half2(1,9);fixed w=1.5x;w+=fixed2(1,0);return float4(v,w,2,3);", [TOP, TOP, 2, 3]),
    ("constructor with a run-time part", "", "fixed2 v=fixed2(a[0],1.5x);v.y+=1h;fixed2 w=fixed2(1.5x,a[1]);w.x+=1h;"
     "return float4(v,w);", [1, 2.5, 2.5, 2]),
    ("run-time value", "", "fixed v=a.x*.5;v.x+=1h;fixed2 w=a.xy;w.x+=1;return float4(v,w,3);", [1.5, 2, 2, 3]),
    ("v[1]*=3f", "", KNOWN + "v[1]*=3f;return float4(v,1,2);", [TOP, -2, 1, 2]),
    ("v[0] in expressions", "", KNOWN + "return float4(v[0]==2,v[0]+1,v[0]*2,v.x==2);", [1, TOP, TOP, 1]),
    ("v.y--", "", KNOWN + "v.y--;return float4(v,1,2);", [TOP, -2, 1, 2]),
    ("v[1]--", "", KNOWN + "v[1]--;v[0]++;return float4(v,1,2);", [TOP, -2, 1, 2]),
    ("v++", "", KNOWN + "v++;return float4(v,1,2);", [TOP, -0.5, 1, 2]),
    ("--v", "", KNOWN + "fixed2 w=--v;return float4(v,w);", [step(1023), -2, step(1023), -2]),
    ("fixed w=v.x+1h", "", KNOWN + "fixed w=v.x+1h;fixed2 z=v*2h;return float4(w,z,2);", [TOP, TOP, -2, 2]),
    ("v.x-v.y", "", KNOWN + "fixed w=v.x-v.y;fixed z=v.x*v.y;return float4(w,z,1,2);", [TOP, -2, 1, 2]),
    ("v.yx*3", "", KNOWN + "return float4(v.yx*3,v.xx-3);", [-2, TOP, 0, 0]),
    ("write in an if", "", KNOWN + "if(a.x>0)v.y-=1h;return float4(v,1,2);", [TOP, -2, 1, 2]),
    ("many writes", "", KNOWN + "for(int i=0;i<22;i++){v.x=v.y;}v.x*=3f;return float4(v,1,2);", [-2, -1.5, 1, 2]),
    ("write in one branch", "", KNOWN + "if(a.x>5)v.y=1;v.x+=1h;return float4(v,1,2);", [TOP, -1.5, 1, 2]),
    ("write in both branches", "", "fixed2 v=1.5;if(a.x>0){v.x=1;}else{v.x=1;}v.x+=1h;v.y+=1h;return float4(v,1,2);",
     [2, TOP, 1, 2]),
    ("struct member", "struct S{fixed2 v;};", "S s;s.v=1.5;s.v.x+=1h;s.v.y*=-3f;return float4(s.v,1,2);", [TOP, -2, 1, 2]),
    ("v[1] of a run-time vector", "", "fixed2 v=a.xy*.1;v[1]=1.5x;v.y+=1h;return float4(v.y,2,1,2);", [TOP, 2, 1, 2]),
    ("v[1] in both branches", "", "fixed2 v=1.5;if(a.x>0)v[1]=1;else v[1]=1;v.x+=1h;v.y+=1h;return float4(v,1,2);",
     [TOP, 2, 1, 2]),
    ("v[1] in one branch", "", "fixed2 v=1.5;if(a.x>0)v[1]=1;v.x+=1h;v.y+=1h;return float4(v,1,2);", [TOP, 2, 1, 2]),
    ("half2 by index to fixed2", "", "half2 h=1.5h;h[1]=3h;fixed2 w=h;w.x+=1h;return float4(w,h);", [TOP, TOP, 1.5, 3]),
    ("nested branches", "", "fixed2 v=1.5;if(a.x>0){if(a.y>0)v.y=1;}v.x+=1h;v.y+=1h;return float4(v,1,2);", [TOP, 2, 1, 2]),
    ("many sums", "", "float2 u=a.xy;u.x=0.25f;float x=u.x;" + "x=x+x;" * 40 + "fixed f=x;return float4(f,1,2,3);",
     [TOP, 1, 2, 3]),
    ("no first value", "", "fixed2 v;v.x=1.5x;v.y=-1.5x;v.x+=1h;v.y*=3f;return float4(v,1,2);", [TOP, -2, 1, 2]),
    ("run-time first value", "", "fixed2 v=a.xy;v.x=1.5x;v.y=-1.5x;v.x+=1h;v.y*=3f;return float4(v,1,2);", [TOP, -2, 1, 2]),
    ("one known component", "", "fixed2 v=a.xy*.1;v.x=1.5x;v.x+=1h;return float4(v.x,1,1,2);", [TOP, 1, 1, 2]),
    ("-v.x", "", "fixed2 v=fixed2(1.5,-2);v.x+=1h;return float4(-v.y,(-v).y,-v[1],2);", [TOP, TOP, TOP, 2]),
    ("v.xy=v.yx", "", "fixed2 v=fixed2(1.5,-1.5);v.xy=v.yx;v.x-=1h;v.y+=1h;return float4(v,1,2);", [-2, TOP, 1, 2]),
    ("index", "", "float q[2]={7,8};return float4(q[1x],1,2,3);", [8, 1, 2, 3]),
    ("macro", "#define P(a,b) a##b", "float P(q,2x)=a.x;return q2x;", [1] * 4),
    ("int2 of bool2", "", "bool2 b=a.xy>1.5;return float4(int2(b),(int2)b);", [0, 1, 0, 1]),
    ("int4 of bool4", "", "return int4(a>2.5);", [0, 0, 1, 1]),
    ("int3 and int2", "", "return float4(int3(a>2.5).z,int2(a.x>0,5),7);", [1, 1, 5, 7]),
    ("bool variable", "", "bool b=a.x>0;int i=int(b);i+=2;return float4(i,1,2,3);", [3, 1, 2, 3]),
]
# parameters of main besides a, body, value
PARAMETERS = [
    ("uniform bool", "uniform bool U=true", "return float4(int(U),(int)U,unsigned int(U),int(!U));", [1, 1, 1, 0]),
    ("uniform bool2", "uniform bool2 U=bool2(true,false)", "return float4(int2(U),(int2)U.yx);", [1, 0, 0, 1]),
]
BAD = [("0xx", "C0127"), ("0x1x", ""), ("1hx", ""), ("1xh", ""), ("1xu", ""), ("1x1", "")]


def rounded(value):
    return struct.unpack("f", struct.pack("f", value))[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    rows = [("expression " + e, "uniform bool U=true;", "return float4(%s,1,2,3);" % e, [v, 1, 2, 3])
            for e, v in EXPRESSIONS]
    rows += PROGRAMS
    rows = [(n, b, "", body, v) for n, b, body, v in rows]
    rows += [(n, "", "," + p, body, v) for n, p, body, v in PARAMETERS]
    rows += [("refusal of " + e, "", "", "float f=%s;return a;" % e, message) for e, message in BAD]
    rows.append(("refusal of an array size", "", "", "float q[2x];return a;", "C1309"))
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"
        for stage in ("fp", "vp"):
            for name, before, parameters, body, value in rows:
                programs += 1
                src.write_text("%s\nfloat4 main(float4 a:TEXCOORD0%s):%s{%s}\n"
                               % (before, parameters, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
                output.unlink(missing_ok=True)
                run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                      str(src)], capture_output=True, text=True, timeout=30)
                text = run.stdout + run.stderr
                if isinstance(value, str):
                    if run.returncode != 1 or output.exists() or value not in text:
                        failures.append("%s %s: exit code %d: %s" % (stage, name, run.returncode, text.strip()[-300:]))
                    continue
                if run.returncode or not output.exists():
                    failures.append("%s %s: refused: %s" % (stage, name, text.strip()[-300:]))
                    continue
                blob = output.read_bytes()
                try:
                    if stage == "fp":
                        actual = fp_eval.evaluate(blob, {"TEX0": A})
                    else:
                        actual = vp.evaluate(blob, {}, inputs={8: A}, binary32=True, predication=True).get(0)
                except Exception as error:  # such as a register that is read but never written
                    failures.append("%s %s: %s: %s" % (stage, name, type(error).__name__, error))
                    continue
                if list(actual) != [rounded(x) for x in value]:
                    failures.append("%s %s: value %s, expected %s" % (stage, name, list(actual), value))
    for failure in failures:
        print("FAIL " + failure)
    print("fixed-literal: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
