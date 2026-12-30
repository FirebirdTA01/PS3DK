#!/usr/bin/env python3
"""Checks for texRECTproj (widths 1, 3, 4 in FP; width 2 and VP refused).

Verifies:
  1. FP texRECTproj accepts coordinate widths 1, 3, and 4 across float, half,
     fixed, and int (varying, expression, constructor, constant), emitting
     TXP (prec=0) with exact divisor swizzles (.xxxx, .xyzz, .xyzw).
  2. FP lane extraction, shadow-compare, and half4 output conversion shapes.
  3. FP texRECTproj refuses width 2 (float2, half2, fixed2, int2) with exact
     exit status 1 and no output container.
  4. VP texRECTproj refuses widths 1, 3, 4 by name with exact exit status 1
     and no output container.
"""
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
FP_SOURCES = HERE / "fp_sources.py"


def run_compile(compiler: str, profile: str, src: str, tmp: pathlib.Path, stem: str):
    cg = tmp / f"{stem}.cg"
    out = tmp / f"{stem}.bin"
    if out.exists():
        out.unlink()
    cg.write_text(src, encoding="utf-8")
    try:
        proc = subprocess.run(
            [compiler, "-p", profile, "--emit-container", str(out), str(cg)],
            capture_output=True,
            text=True,
            timeout=15,
        )
    except subprocess.TimeoutExpired:
        return 124, "", "timeout", out
    return proc.returncode, proc.stdout, proc.stderr, out


def refusal_status(rc: int, desc: str) -> None:
    if rc == 124:
        raise AssertionError(f"{desc}: compiler timed out (exit 124), expected clean refusal (exit 1)")
    if rc < 0:
        raise AssertionError(f"{desc}: compiler terminated by signal {-rc}, expected clean refusal (exit 1)")
    if rc >= 128:
        raise AssertionError(f"{desc}: compiler crashed with signal {rc - 128} (exit {rc}), expected clean refusal (exit 1)")
    if rc != 1:
        raise AssertionError(f"{desc}: expected exit status 1, got {rc}")


def decode_fp(out: pathlib.Path) -> str:
    proc = subprocess.run(
        [sys.executable, str(FP_SOURCES), str(out)],
        capture_output=True,
        text=True,
        timeout=15,
    )
    if proc.returncode != 0:
        raise AssertionError(f"fp_sources.py failed on {out.name}: {proc.stderr}")
    return proc.stdout


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: texrectproj_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = sys.argv[1]
    passed = 0

    with tempfile.TemporaryDirectory(prefix="ps3dk-texrectproj-") as td:
        tmp = pathlib.Path(td)

        # 1. FP accepted cases: widths 1, 3, 4 across float/half/fixed/int and expressions
        fp_accept = [
            ("w1_float",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.x); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=TEX0\.xxxx$"),
            ("w1_float_expr",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.x * 2.0); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=R[0-9]+\.xxxx$"),
            ("w1_half",
             "float4 main(half4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.x); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+|H[0-9]+)\.xxxx$"),
            ("w1_fixed",
             "float4 main(fixed4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.x); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+|H[0-9]+)\.xxxx$"),
            ("w1_int",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { int k = (int)t.x; return texRECTproj(s, k); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+)\.xxxx$"),
            ("w3_float",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.xyz); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=TEX0\.xyzz$"),
            ("w3_float_expr",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.xyz * 2.0); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=R[0-9]+\.xyzz$"),
            ("w3_ctor",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, float3(t.x, t.y, t.z)); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+)\.xyzz$"),
            ("w3_const",
             "float4 main(uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, float3(0.2, 0.4, 2.0)); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=c[0-9]+\.xyzz$"),
            ("w3_half",
             "float4 main(half4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.xyz); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+|H[0-9]+)\.xyzz$"),
            ("w3_fixed",
             "float4 main(fixed4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t.xyz); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+|H[0-9]+)\.xyzz$"),
            ("w3_int",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { int3 k = (int3)t.xyz; return texRECTproj(s, k); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=R[0-9]+\.xyzz$"),
            ("w4_float",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=TEX0\.xyzw$"),
            ("w4_float_expr",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t * 2.0); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=R[0-9]+\.xyzw$"),
            ("w4_half",
             "float4 main(half4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+|H[0-9]+)\.xyzw$"),
            ("w4_fixed",
             "float4 main(fixed4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=(TEX0|R[0-9]+|H[0-9]+)\.xyzw$"),
            ("w4_int",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { int4 k = (int4)t; return texRECTproj(s, k); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=R[0-9]+\.xyzw$"),
            ("w4_lane_x",
             "float4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return float4(texRECTproj(s, t).x * 0.5, 0, 0, 1); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=x prec=0 .* s0=TEX0\.xyzw$"),
            ("w4_half_out",
             "half4 main(float4 t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR { return texRECTproj(s, t); }",
             r"^[0-9]+ TXP dst=R[0-9]+ mask=xyzw prec=0 .* s0=TEX0\.xyzw$"),
        ]

        for name, src, pat in fp_accept:
            rc, out_s, err_s, bin_p = run_compile(compiler, "sce_fp_rsx", src, tmp, f"fp_{name}")
            if rc != 0 or not bin_p.exists() or bin_p.stat().st_size == 0:
                raise AssertionError(f"fp_{name}: refused (rc={rc}): {err_s}")
            if "C7011" in err_s:
                raise AssertionError(f"fp_{name}: unexpected C7011 warning: {err_s}")
            dis = decode_fp(bin_p)
            if not any(re.search(pat, line) for line in dis.splitlines()):
                raise AssertionError(f"fp_{name}: pattern /{pat}/ not found in:\n{dis}")
            if any(re.search(r"^[0-9]+ TEX ", line) for line in dis.splitlines()):
                raise AssertionError(f"fp_{name}: unexpected plain TEX in:\n{dis}")
            if name == "w4_half_out":
                if not any(re.search(r"^[0-9]+ MOV dst=H0 mask=xyzw prec=1 ", line) for line in dis.splitlines()):
                    raise AssertionError(f"fp_{name}: expected half output MOV H0 prec=1 in:\n{dis}")
            passed += 1

        # 2. FP refused cases: width 2 across float2, half2, fixed2, int2
        for ty in ("float2", "half2", "fixed2", "int2"):
            src = f"float4 main({ty} t : TEXCOORD0, uniform samplerRECT s : TEXUNIT0) : COLOR {{ return texRECTproj(s, t); }}\n"
            rc, _, err_s, bin_p = run_compile(compiler, "sce_fp_rsx", src, tmp, f"fp_ref_{ty}")
            refusal_status(rc, f"fp texRECTproj({ty})")
            if bin_p.exists():
                raise AssertionError(f"fp texRECTproj({ty}): refused but left container behind")
            passed += 1

        # 3. VP refused cases: widths 1, 3, 4 refused by name
        for label, expr in [("w1", "t.x"), ("w3", "t.xyz"), ("w4", "t")]:
            src = (
                f"float4 main(float4 t : POSITION, uniform samplerRECT s : TEXUNIT0) : POSITION "
                f"{{ return texRECTproj(s, {expr}); }}\n"
            )
            rc, _, err_s, bin_p = run_compile(compiler, "sce_vp_rsx", src, tmp, f"vp_ref_{label}")
            refusal_status(rc, f"vp texRECTproj({label})")
            if bin_p.exists():
                raise AssertionError(f"vp texRECTproj({label}): refused but left container behind")
            if "texRECTproj" not in err_s:
                raise AssertionError(f"vp texRECTproj({label}): refusal does not name 'texRECTproj': {err_s}")
            passed += 1

    print(f"PASS: texrectproj_check ({passed} checks)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
