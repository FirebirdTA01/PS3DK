"""Integer literals, and ++ and -- on bool.

Measured on the established compiler, in both stages: decimal, octal and
hexadecimal literals can have any number of `u` after them.  A literal above
2147483647 is an unsigned int, one above 4294967295 is an error.  Constant
arithmetic wraps at 32 bits in every step, in array indices and sizes too, and
a constant int next to an unsigned int is unsigned.  ++ and -- need a number,
and a bool is none, although `b += 1` is accepted.
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

A = [1.0, 2.0, 3.0, 4.0]
BIG = 4294967295
# literal, its value as a float
LITERALS = [
    ("0x7FFFFFFF", 0x7FFFFFFF), ("0x80000000", 0x80000000), ("0xFFFFFFFF", BIG), ("0XfF", 255), ("0xFFf", 4095),
    ("0x00000000001", 1), ("0xffu", 255), ("0x1U", 1), ("0xFFFFFFFFu", BIG), ("010", 8), ("037777777777", BIG),
    ("00000000000000000000001", 1), ("0", 0), ("0u", 0), ("1u", 1), ("1U", 1), ("1uu", 1), ("2147483647", 2147483647),
    ("2147483648", 2147483648), ("4294967295", BIG), ("-2147483648", 2147483648), ("-4294967295", 1), ("-5u", BIG - 4),
    ("- 0x80000000", 0x80000000), ("1e2", 100), ("0e0", 0), ("1h", 1),
]
BAD = [("0x100000000", "C0126"), ("4294967296", "C0125"), ("040000000000", "C0125"),
       ("99999999999999999999999999", "C0125"), ("0x", "C0127"), ("0X", "C0127"), ("0xu", "C0127"), ("08", "C0128"),
       ("019", "C0128"), ("1L", ""), ("1.0u", ""), ("1uf", ""), ("0x10h", ""), ("0x10.5", ""), ("0x1p3", ""),
       ("1 u", ""), ("0b11", ""), ("0xFFFFFFFF.0", "")]
EXPRESSIONS = [
    ("5u/2", 2), ("7u%4", 3), ("-1<5u", 0), ("(-1)<5u", 0), ("2147483648>1", 1), ("0xFFFFFFFF==-1", 1),
    ("0xFFFFFFFF<0", 0), ("-5u/2", 2147483645), ("5u-6", BIG), ("5u-6u", BIG), ("a.x*3u", 3), ("true+3u", 4),
    ("5u&&1", 1), ("5u?1:2", 1), ("min(5u,-1)", -1), ("max(3000000000,1)", 3000000000), ("abs(-3u)", BIG - 2),
    ("(int)4294967295", -1), ("int(3000000000)", -1294967296), ("int(5u)", 5), ("unsigned int(-5)", BIG - 4),
    ("unsigned int(5)", 5), ("int((unsigned int)a.x)", 1), ("float(3000000000)", 3000000000),
    ("2147483648+2147483648", 0), ("3000000000*2", 1705032704), ("(a.x>0)?5u:-1", 5), ("0x10+010+1", 25),
    ("bool(3000000000)", 1), ("int2(0xFFFFFFFF,1).x", -1), ("unsigned int2(0xFFFFFFFF,1).x", BIG),
]
# index of a three-element array, the element that is read
INDICES = [
    ("(0xffffffffu+2u)%3u", 1), ("(-1u)/0xffffffffu", 1), ("(0xffffffffu+3u)%3u", 2), ("(2147483647+2)%2+1", 0),
    ("(2147483647+1)/(-2147483647-1)", 1), ("(-1)/0xffffffffu", 1), ("(-1)%2u", 1), ("(0u-1u)%2u", 1),
    ("1u-2u+2u", 1), ("(65536*65536)+1", 1), ("(65536u*65536u)+1u", 1), ("-(0u-1u)", 1), ("(int)(0u-1u)+2", 1),
    ("((unsigned int)-1)%2", 1), ("2*(0x80000000/0x40000000)-3", 1), ("(-7)%4u-1", 0), ("-4294967295", 1),
]
CONSTANTS = "static const unsigned int N=0xffffffff;static const int M=0xffffffff;static const unsigned int K=-1;"
# array size, its value
SIZES = [("(0xffffffffu+2u)%3u", 1), ("(0xffffffffu+3u)%3u", 2), ("(-1u)/0xffffffffu", 1), ("0xffffffffu+4u", 3),
         ("(-1)/0xffffffffu+1", 2), ("-4294967295", 1), ("(2147483647+1)/(-2147483647-1)", 1), ("N+4", 3),
         ("M+4", 3), ("K+3u", 2), ("N/M+1", 2)]
# header of a loop, its iterations
LOOPS = [("int i=0;i<1u;i++", 1), ("int i=0;i<3u;i++", 3), ("int i=0u;i<3;i++", 3), ("unsigned int i=0;i<3;i++", 3),
         ("int i=-1;i<1u;i++", 0), ("int i=-1;i<2;i++", 3), ("int i=0;i!=2u;i++", 2), ("int i=0;i<=2u;i+=1u", 3),
         ("int i=0;i<T;i++", 3), ("int i=3;i>0u;i--", 3), ("int i=0;i<1u+1u;i++", 2), ("float i=0;i<2u;i++", 2),
         ("int i=0;i<0u;i++", 0)]
OVERLOADS = ("float f(int i){return 1;}float f(unsigned int i){return 2;}float f(float i){return 3;}")
# expression, the parameter type f is called for (1 int, 2 unsigned int), value for a=(1,2,3,4)
# `k+-1` is k-1 here, as at 32 bits; the reference adds 4294967295 to the float.
MIXED = [("-1+2u", 2, 1), ("-1-2u", 2, BIG - 2), ("-1*2u", 2, BIG - 1), ("-1/2u", 2, 2147483647), ("-1%2u", 2, 1),
         ("2u-1", 2, 1), ("2u/-1", 2, 0), ("i+k", 2, 1), ("k+i", 2, 1), ("j-k", 2, -1), ("j*k", 2, 6), ("k/j", 2, 1),
         ("k%j", 2, 1), ("k/-1", 2, 0), ("k+-1", 2, 2), ("i+j", 1, 0),
         ("false?1u:-1", 2, BIG), ("true?-1:1u", 2, BIG), ("a.x<0?1u:-1", 2, BIG), ("a.x>0?-1:k", 2, BIG),
         ("a.x<0?1u:i", 2, -2), ("(false?1u:-1)/2", 2, 2147483647)]
VECTORS = [("a.x<0?unsigned int2(1,2):int2(-1,-2)", [BIG, BIG - 1]), ("int2(-1,-2)+unsigned int2(0,1)", [BIG, BIG]),
           ("unsigned int2(0,1)+int2(-1,-2)", [BIG, BIG]), ("int2(-1,-2)*1u", [BIG, BIG - 1]),
           ("int2(-1,5)/2u", [2147483647, 2]), ("unsigned int2(5,7)%int2(-3,3)", [5, 1]),
           ("int2(-1,5)/2", [0, 2]), ("float2(a[-4294967295],a[0xffffffffu+2u])", [2, 2])]
# semantic of the input, the texture coordinate it reads or part of the message
SEMANTICS = [("TEXCOORD[1]", 1), ("TEXCOORD[0x1]", 1), ("TEXCOORD[0x2]", 2), ("TEXCOORD[01]", 1), ("TEXCOORD[N]", 1),
             ("TEXCOORD[0x]", "C0127"), ("TEXCOORD[08]", "C0128"), ("TEXCOORD[2u]", "Expected integer index"),
             ("TEXCOORD[1.0]", "Expected integer index"), ("TEXCOORD[4294967296]", "C0125"),
             ("TEXCOORD[0x100000001]", "C0126")]
# name, file scope, body, value
PROGRAMS = [
    ("hexadecimal array size", "", "float q[0x2];q[0]=a.x;q[1]=a.y;return float4(q[0x1],q[0],0,1);", [2, 1, 0, 1]),
    ("octal array size", "static const float q[010]={1,2,3,4,5,6,7,8};", "return q[7];", [8, 8, 8, 8]),
    ("unsigned array size", "", "float q[2u];q[1u]=a.x;return float4(q[1],1,2,3);", [1, 1, 2, 3]),
    ("loop", "", "float r=0;for(int i=0;i<0x3;i++)r+=a.x;return float4(r,1,2,3);", [3, 1, 2, 3]),
    ("unsigned loop", "", "float r=0;for(unsigned int i=0u;i<3u;i++)r+=a.x;return float4(r,1,2,3);", [3, 1, 2, 3]),
    ("int variable", "", "int i=0xFFFFFFFF;return float4(i,i<0,i/2,3);", [-1, 1, 0, 3]),
    ("unsigned variable", "", "unsigned int i=0xFFFFFFFF;return float4(i,i<0,i/2,3);", [BIG, 0, 2147483647, 3]),
    ("added to an int", "", "int i=1;i+=0xFFFFFFFF;return float4(i,1,2,3);", [0, 1, 2, 3]),
    ("static const", "static const float k=4294967295;static const int n=0xFFFFFFFF;", "return float4(k,n,2,3);",
     [BIG, -1, 2, 3]),
    ("uniform defaults", "uniform float q=4294967295;uniform int r=0xFFFFFFFF;uniform unsigned int s=0xFFFFFFFF;",
     "return float4(q,r,s,3);", [BIG, -1, BIG, 3]),
    ("macros", "#define N 0x10\n#if N==16\n#define M 0xFFu\n#endif", "return float4(N,M,2,3);", [16, 255, 2, 3]),
    ("pasted names", "#define P(a,b) a##b\nfloat f2u(float x){return x*2;}", "float P(q,2u)=a.x;return P(f,2u)(q2u);",
     [2, 2, 2, 2]),
    ("overloads", "float f(int x){return 1;}float f(unsigned int x){return 2;}float f(float x){return 3;}",
     "return float4(f(1),f(1u),f(0xFF),f(3000000000));", [1, 2, 1, 2]),
    ("bool += and *=", "", "bool b=a.x>0;b+=1;bool c=a.x>0;c*=2;return float4(b,c,2,3);", [1, 1, 2, 3]),
    ("++ on numbers", "", "int i=a.x>0;i++;float2 f=a.xy;--f;return float4(i,f,3);", [2, 0, 1, 3]),
]
NOT_BOOL = [
    ("b++", "bool b=a.x>0;b++;"), ("++b", "bool b=a.x>0;++b;"), ("b--", "bool b=a.x>0;b--;"),
    ("--b", "bool b=a.x>0;--b;"), ("vector", "bool2 b=a.xy>0;b++;"), ("component", "bool2 b=a.xy>0;b.x++;"),
    ("components", "bool4 b=a>0;b.xy++;"), ("element", "bool q[2]={true,false};q[0]++;"),
    ("member", "S s;s.b=a.x>0;s.b++;"), ("loop", "for(bool b=false;b<true;b++)a+=1;"),
]


def text_at(blob, offset):
    return blob[offset:blob.index(0, offset)].decode() if offset else ""


def rounded(value):
    return struct.unpack("f", struct.pack("f", value))[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    rows = [("literal " + l, "", "float f=%s;return float4(f,1,2,3);" % l, [v, 1, 2, 3]) for l, v in LITERALS]
    rows += [("expression " + e, "", "return float4(%s,1,2,3);" % e, [v, 1, 2, 3]) for e, v in EXPRESSIONS]
    rows += PROGRAMS
    rows += [("refusal of " + l, "", "float f=%s;return float4(f,1,2,3);" % l, message) for l, message in BAD]
    rows += [("refusal of ++, " + n, "struct S{bool b;};", b + "return a;", "invalid argument type 'bool") for n, b in NOT_BOOL]
    rows += [("refusal of a huge array", "", "float q[0xFFFFFFFF];return a;", "array size is too large"),
             ("refusal of an empty array", "", "float q[0];return a;", "array size must be positive"),
             ("refusal of ten values for q[010]", "static const float q[010]={1,2,3,4,5,6,7,8,9,10};", "return q[7];", "")]
    q = "static const float q[3]={4,7,11};"
    for index, element in INDICES:
        for before in (q, q.replace("static const", "uniform")):
            rows.append(("%s index %s" % (before.split()[0], index), before, "return float4(q[%s],1,2,3);" % index,
                         [(4, 7, 11)[element], 1, 2, 3]))
    for size, count in SIZES:
        values = ",".join(str(k + 1) for k in range(count))
        rows.append(("size " + size, CONSTANTS, "float w[%s]={%s};return float4(w[%d],1,2,3);" % (size, values, count - 1),
                     [count, 1, 2, 3]))
        rows.append(("refusal of one value too many for size " + size, CONSTANTS,
                     "float w[%s]={%s,9};return a;" % (size, values), "for an array of %d" % count))
    rows += [("loop " + h, "static const unsigned int T=3;", "float r=0;for(%s)r+=a.x;return float4(r,1,2,3);" % h,
              [n, 1, 2, 3]) for h, n in LOOPS]
    rows += [("mixed " + e, OVERLOADS, "int i=a.x-3;int j=a.y;unsigned int k=a.z;return float4(f(%s),%s,2,3);" % (e, e),
              [kind, v, 2, 3]) for e, kind, v in MIXED]
    rows += [("vector " + e, "", "return float4(%s,2,3);" % e, v + [2, 3]) for e, v in VECTORS]
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"
        for stage in ("fp", "vp"):
            for name, before, body, value in rows:
                programs += 1
                src.write_text("%s\nfloat4 main(float4 a:TEXCOORD0):%s{%s}\n"
                               % (before, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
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
                if stage == "fp":
                    actual = fp_eval.evaluate(blob, {"TEX0": A})
                else:
                    actual = vp.evaluate(blob, {}, inputs={8: A}, binary32=True, predication=True).get(0)
                if list(actual) != [rounded(x) for x in value]:
                    failures.append("%s %s: value %s, expected %s" % (stage, name, list(actual), value))
            for semantic, wanted in SEMANTICS:
                programs += 1
                src.write_text("#define N 1\nfloat4 main(float4 a:%s):%s{return a;}\n"
                               % (semantic, "COLOR" if stage == "fp" else "POSITION"), encoding="utf-8")
                output.unlink(missing_ok=True)
                run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                      str(src)], capture_output=True, text=True, timeout=30)
                text = run.stdout + run.stderr
                if isinstance(wanted, str):
                    if run.returncode != 1 or output.exists() or wanted not in text:
                        failures.append("%s %s: exit code %d: %s" % (stage, semantic, run.returncode, text.strip()[-300:]))
                    continue
                if run.returncode or not output.exists():
                    failures.append("%s %s: refused: %s" % (stage, semantic, text.strip()[-300:]))
                    continue
                blob = output.read_bytes()
                units = [[k, k + 0.25, k + 0.5, 1.0] for k in range(4)]
                if stage == "fp":
                    actual = fp_eval.evaluate(blob, {"TEX%d" % k: units[k] for k in range(4)})
                    resource = 3220 + wanted
                else:
                    actual = vp.evaluate(blob, {}, inputs={8 + k: units[k] for k in range(4)}, binary32=True,
                                         predication=True).get(0)
                    resource = 2121 + wanted
                table = int.from_bytes(blob[16:20], "big")
                records = {}
                for k in range(int.from_bytes(blob[12:16], "big")):
                    fields = struct.unpack(">12I", blob[table + 48 * k:table + 48 * k + 48])
                    records[text_at(blob, fields[4])] = fields[1]
                if list(actual) != units[wanted] or records.get("a") != resource:
                    failures.append("%s %s: value %s, resource %s" % (stage, semantic, list(actual), records.get("a")))
    for failure in failures:
        print("FAIL " + failure)
    print("integer-literal: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
