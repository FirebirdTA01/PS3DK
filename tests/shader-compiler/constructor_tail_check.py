"""Compare a partially used final vector with an explicit leading swizzle."""
from pathlib import Path
import re
import subprocess
import sys

from fp_sources import instructions, ucode_words


compiler, work = sys.argv[1:]
source = Path(work) / "tail.cg"
output = source.with_suffix(".bin")


def compile_case(text, lines=(), profile="sce_fp_rsx", refusal=None):
    output.unlink(missing_ok=True)
    source.write_text(text, encoding="utf-8")
    result = subprocess.run([compiler, "-p", profile, "--emit-container", str(output), str(source)],
                            capture_output=True, text=True, timeout=20)
    log = result.stdout + result.stderr
    if refusal:
        if result.returncode != 1 or output.exists() or refusal not in log:
            raise SystemExit(f"expected refusal {refusal}\n{text}\n{log}")
        return
    locations = re.findall(r"tail.cg:(\d+):\d+: warning: C7541:", log)
    if result.returncode or sorted(map(int, locations)) != list(lines):
        raise SystemExit(f"expected C7541 on lines {lines}\n{text}\n{log}")
    return output.read_bytes()


def program(body, args="", prefix="", semantic="COLOR"):
    return f"{prefix}\nfloat4 main(float4 v:TEXCOORD0{args}):{semantic} {{\n{body}\n}}\n"


def check(text, explicit, lines=(3,), profile="sce_fp_rsx"):
    data = compile_case(text, lines, profile)
    if data != compile_case(explicit, profile=profile):
        raise SystemExit(f"constructor differs from explicit lanes\n{text}\n{explicit}")
    return data


# Warn at the constructor once, independent of call count.
for result in ("v.xyz", "pick(v)+pick(v.wzyx)"):
    text = program(f"return float4({result},1);",
                   prefix="float3 pick(float4 t) {\n    return float3(t.xy,t.zw);\n}")
    check(text, text.replace("t.zw", "t.z"), (2,))

for stage, semantic in (("sce_vp_rsx", "POSITION"), ("sce_fp_rsx", "COLOR")):
    body = "return float4(float2(v.y,v.wzyx),0,1);"
    check(program(body, semantic=semantic), program(body.replace("v.wzyx", "v.w"), semantic=semantic),
          profile=stage)

for kind in ("float", "half", "fixed", "int", "bool"):
    text = program(f"return float4({kind}3(v.xy,v.wz),1);")
    check(text, text.replace("v.wz", "v.w"))
    text = program(f"return float4(float3(v.xy,{kind}2(v.wz)),1);")
    check(text, text.replace("2(v.wz)", "2(v.wz).x"))

for prefix, args in (("static const float3 a=VALUE;", ""), ("float3 a=VALUE;", ""),
                     ("", ",uniform float3 a=VALUE")):
    text = program("return float4(v.xyz+a,1);", args, prefix)
    check(text.replace("VALUE", "float3(float2(1,2),float2(3,4))"),
          text.replace("VALUE", "float3(1,2,3)"), (1 if prefix else 2,))

text = program("return float4(float3(v.x,float3(v.xy,v.zw)),1);")
check(text, text.replace("float3(v.xy,v.zw)", "float3(v.xy,v.z).xy"), (3, 3))
text = program("float4 r=v; r.zyx=float3(v.xy,v.wz).zyx; return r;")
check(text, text.replace("v.wz", "v.w"))
text = program("return float4(float3(v.xy,m[0]),1);", ",uniform float4x4 m")
check(text, text.replace("m[0]", "m[0].x"))

# The last argument runs once, even when the increment is in a discarded lane.
text = program("int i=0; float3 a=float3(v.xy,float2(v.z,i++)); return float4(a,i);")
check(text, text.replace("float2(v.z,i++)", "float2(v.z,0).x").replace("float4(a,i)", "float4(a,1)"))
text = program("float i=v.z; float3 a=float3(v.xy,bump(i)); return float4(a,i);",
               prefix="float2 bump(inout float i) { i+=1; return float2(i,i*i); }")
check(text, text.replace("bump(i)", "bump(i).x"))
text = program("return float4(float3(v.x,tex2D(s,v.xy)),1);", ",uniform sampler2D s")
data = check(text, text.replace("tex2D(s,v.xy)", "tex2D(s,v.xy).xy"))
if sum((w[0] >> 24) & 63 == 0x17 for w, _ in instructions(ucode_words(data))) != 1:
    raise SystemExit("expected exactly one TEX")

for body, args, width in (
        ("return float4(float2(v.xy,v.zw),0,1);", "", 2),
        ("return float4(v.xy,v.w);", "", 4),
        ("return float4(float3(v.xy,v.zw,v.x),1);", "", 3),
        ("return float4(float3(v.xy,m),1);", ",uniform float2x2 m", 3),
        ("float3 a={v.xy,v.zw}; return float4(a,1);", "", 3)):
    compile_case(program(body, args), refusal=f"constructor requires {width} components")
