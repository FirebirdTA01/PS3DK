#!/usr/bin/env python3
"""Checks for the 100 FP-only typed texture forms and the plain proj, bias and lod functions.

Verifies:
  1. All 20 fixed-point base fetches (x1..x4tex{1D,2D,3D,CUBE,RECT}) emit FP TEX
     with prec=2 (FX12) and the exact lane writemask.
  2. All 60 projective typed fetches ({f,h,x}{1..4}tex{1D,2D,3D,CUBE,RECT}proj)
     emit FP TXP with prec=2 for x* and prec=0 for f*/h*, exact lane writemask,
     and exact divisor swizzles (.xxxx, .xxyy, .xyyz, .xyzz, .xyzw).
  3. All 20 half bias/lod fetches (h{1..4}tex{2D,3D}{bias,lod} and
     h4tex{CUBE,RECT}{bias,lod}) emit FP TXB/TXL with prec=0, exact lane
     writemask, and s1=TEX0.wwww.
  4. All new typed forms are refused in sce_vp_rsx (exact exit 1, no output),
     while an unreachable fragment helper calling x4tex2D does not fail VP.
  5. Forms refused by the established compiler (f*/x* bias/lod, h*1D bias/lod,
     h1..3tex{CUBE,RECT}{bias,lod}, and invalid coordinate widths) refuse with
     exact exit status 1 and no output container.
  6. The plain functions tex{1D,3D,CUBE}proj and tex{1D,3D,CUBE,RECT}{bias,lod}
     emit TXP, TXB and TXL; a scalar coordinate repeats; the bias of a swizzled
     coordinate is its w as written.
"""
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
FP_SOURCES = HERE / "fp_sources.py"

MASK_BY_W = {1: "x", 2: "xy", 3: "xyz", 4: "xyzw"}


def run_compile(compiler: str, profile: str, src: str, tmp: pathlib.Path, stem: str,
                entry: str | None = None):
    cg = tmp / f"{stem}.cg"
    out = tmp / f"{stem}.bin"
    if out.exists():
        out.unlink()
    cg.write_text(src, encoding="utf-8")
    cmd = [compiler, "-p", profile]
    if entry:
        cmd += ["-e", entry]
    cmd += ["--emit-container", str(out), str(cg)]
    try:
        proc = subprocess.run(cmd, capture_output=True, text=True, timeout=15)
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


def wrap_return(expr: str, w: int) -> str:
    if w == 4:
        return expr
    if w == 3:
        return f"float4({expr}, 1.0)"
    if w == 2:
        return f"float4({expr}, 0.0, 1.0)"
    return f"float4({expr}, 0.0, 0.0, 1.0)"


def check_fp_form(compiler: str, tmp: pathlib.Path, fn: str, sampler: str,
                  coord_expr: str, w: int, expect_op: str, expect_prec: int,
                  extra_re: str | None = None, allow_c7011: bool = False) -> None:
    body = wrap_return(f"{fn}(s, {coord_expr})", w)
    src = (
        f"float4 main(float4 t : TEXCOORD0, uniform {sampler} s : TEXUNIT0) : COLOR "
        f"{{ return {body}; }}\n"
    )
    rc, _, err_s, bin_p = run_compile(compiler, "sce_fp_rsx", src, tmp, f"fp_{fn}_{w}")
    if rc != 0 or not bin_p.exists() or bin_p.stat().st_size == 0:
        raise AssertionError(f"{fn}({coord_expr}): refused (rc={rc}): {err_s}")
    if not allow_c7011 and "C7011" in err_s:
        raise AssertionError(f"{fn}({coord_expr}): unexpected C7011 warning: {err_s}")
    dis = decode_fp(bin_p)
    mask = MASK_BY_W[w]
    pat = rf"^[0-9]+ {expect_op} dst=[RH][0-9]+ mask={mask} prec={expect_prec} "
    if not any(re.search(pat, line) for line in dis.splitlines()):
        raise AssertionError(f"{fn}({coord_expr}): expected /{pat}/ in:\n{dis}")
    if extra_re and not any(re.search(extra_re, line) for line in dis.splitlines()):
        raise AssertionError(f"{fn}({coord_expr}): expected /{extra_re}/ in:\n{dis}")


def main() -> int:
    if len(sys.argv) < 2:
        print("usage: typed_texture_forms_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    compiler = sys.argv[1]
    passed = 0

    with tempfile.TemporaryDirectory(prefix="ps3dk-typed-tex-") as td:
        tmp = pathlib.Path(td)

        # 1. All 20 fixed-point base fetches (x1..x4tex*) -> TEX prec=2
        base_specs = [
            ("1D", "sampler1D", "t.x"),
            ("2D", "sampler2D", "t.xy"),
            ("3D", "sampler3D", "t.xyz"),
            ("CUBE", "samplerCUBE", "t.xyz"),
            ("RECT", "samplerRECT", "t.xy"),
        ]
        for tgt, st, coord in base_specs:
            for w in range(1, 5):
                check_fp_form(compiler, tmp, f"x{w}tex{tgt}", st, coord, w, "TEX", 2)
                passed += 1

        # 2. All 60 projective typed fetches ({f,h,x}{1..4}tex*proj) -> TXP prec=0 or 2
        proj_specs = [
            ("1D", "sampler1D", "t.xy", r"s0=TEX0\.xxyy$"),
            ("2D", "sampler2D", "t.xyz", r"s0=TEX0\.xyzz$"),
            ("3D", "sampler3D", "t", r"s0=TEX0\.xyzw$"),
            ("CUBE", "samplerCUBE", "t", r"s0=TEX0\.xyzw$"),
            ("RECT", "samplerRECT", "t.xyz", r"s0=TEX0\.xyzz$"),
        ]
        for tgt, st, coord, swz_re in proj_specs:
            for pfx, prec in (("f", 0), ("h", 0), ("x", 2)):
                for w in range(1, 5):
                    check_fp_form(compiler, tmp, f"{pfx}{w}tex{tgt}proj", st, coord, w, "TXP", prec, swz_re)
                    passed += 1

        # Extra coordinate-width swizzle checks on projective forms
        check_fp_form(compiler, tmp, "f4tex1Dproj", "sampler1D", "t.x", 4, "TXP", 0, r"s0=TEX0\.xxxx$")
        check_fp_form(compiler, tmp, "f4tex1Dproj", "sampler1D", "t.xyz * 2.0", 4, "TXP", 0, r"s0=R[0-9]+\.xyyz$")
        check_fp_form(compiler, tmp, "x4tex1Dproj", "sampler1D", "t", 4, "TXP", 2, r"s0=TEX0\.xyyz$", allow_c7011=True)
        check_fp_form(compiler, tmp, "f4tex2Dproj", "sampler2D", "t", 4, "TXP", 0, r"s0=TEX0\.xyzw$")
        check_fp_form(compiler, tmp, "x4texRECTproj", "samplerRECT", "t", 4, "TXP", 2, r"s0=TEX0\.xyzz$", allow_c7011=True)
        passed += 5

        # 3. All 20 half bias/lod fetches -> TXB / TXL prec=0 with s1=TEX0.wwww
        bias_lod_specs = [
            ("2D", "sampler2D", (1, 2, 3, 4)),
            ("3D", "sampler3D", (1, 2, 3, 4)),
            ("CUBE", "samplerCUBE", (4,)),
            ("RECT", "samplerRECT", (4,)),
        ]
        for tgt, st, widths in bias_lod_specs:
            for var, op in (("bias", "TXB"), ("lod", "TXL")):
                for w in widths:
                    check_fp_form(compiler, tmp, f"h{w}tex{tgt}{var}", st, "t", w, op, 0, r"s0=TEX0\.xyzw s1=TEX0\.wwww$")
                    passed += 1

        # 4. VP refusals across all new typed texture categories
        vp_refusals = [
            ("x1tex1D", "sampler1D", "t.x"),
            ("x4tex2D", "sampler2D", "t.xy"),
            ("x4texRECT", "samplerRECT", "t.xy"),
            ("f4tex1Dproj", "sampler1D", "t.xy"),
            ("f4tex2Dproj", "sampler2D", "t.xyz"),
            ("h3tex3Dproj", "sampler3D", "t"),
            ("x4texRECTproj", "samplerRECT", "t.xyz"),
            ("h4tex2Dbias", "sampler2D", "t"),
            ("h4tex2Dlod", "sampler2D", "t"),
            ("h4texCUBEbias", "samplerCUBE", "t"),
            ("h4texRECTlod", "samplerRECT", "t"),
        ]
        for fn, st, coord in vp_refusals:
            w = int(fn[1])
            body = wrap_return(f"{fn}(s, {coord})", w)
            src = (
                f"float4 main(float4 t : POSITION, uniform {st} s : TEXUNIT0) : POSITION "
                f"{{ return {body}; }}\n"
            )
            rc, _, err_s, bin_p = run_compile(compiler, "sce_vp_rsx", src, tmp, f"vp_ref_{fn}")
            refusal_status(rc, f"vp {fn}")
            if bin_p.exists():
                raise AssertionError(f"vp {fn}: refused but left container behind")
            if fn not in err_s:
                raise AssertionError(f"vp {fn}: refusal does not name '{fn}': {err_s}")
            passed += 1

        # Unreachable fragment helper in a multi-entry file must NOT break VP entry
        multi_src = (
            "float4 fp_main(float4 t : TEXCOORD0, uniform sampler2D s : TEXUNIT0) : COLOR "
            "{ return x4tex2D(s, t.xy); }\n"
            "float4 vp_main(float4 p : POSITION) : POSITION { return p; }\n"
        )
        rc, _, err_s, bin_p = run_compile(compiler, "sce_vp_rsx", multi_src, tmp, "vp_unused_fp", entry="vp_main")
        if rc != 0 or not bin_p.exists():
            raise AssertionError(f"vp_unused_fp: unreachable x4tex2D broke VP entry (rc={rc}): {err_s}")
        passed += 1

        # A default in a prototype counts only where a call uses it
        lod = "h4tex2Dlod(s, float4(1, 2, 3, 4))"
        head = "uniform sampler2D s : TEXUNIT1;\n"
        entry = "float4 main(float4 a : POSITION) : POSITION "
        proto = f"float4 f(float4 p = {lod});\n"
        body = "float4 f(float4 p) { return p; }\n"
        for stem, src, accepted in (
            ("supplied", f"{proto}{entry}{{ return f(a); }}\n{body}", True),
            ("omitted", f"{proto}{entry}{{ return f(); }}\n{body}", False),
            ("omitted_in_helper", f"{proto}float4 g() {{ return f(); }}\n{entry}{{ return g(); }}\n{body}", False),
            ("omitted_unused", f"{proto}float4 g() {{ return f(); }}\n{entry}{{ return f(a); }}\n{body}", True),
            ("other_omitted", f"float4 f(float4 p = {lod}, float k = 2.0);\n{entry}{{ return f(a); }}\n"
                              "float4 f(float4 p, float k) { return p * k; }\n", True),
            ("replaced", f"{proto}float4 f(float4 p = float4(1, 1, 1, 1)) {{ return p; }}\n{entry}{{ return f(); }}\n", True),
            ("definition", f"float4 f(float4 p = {lod}) {{ return p; }}\n{entry}{{ return f(a); }}\n", False),
        ):
            rc, _, err_s, bin_p = run_compile(compiler, "sce_vp_rsx", head + src, tmp, f"vp_default_{stem}")
            if accepted and (rc != 0 or not bin_p.exists()):
                raise AssertionError(f"vp default {stem}: refused (rc={rc}): {err_s}")
            if not accepted:
                refusal_status(rc, f"vp default {stem}")
                if "h4tex2Dlod" not in err_s:
                    raise AssertionError(f"vp default {stem}: refusal does not name h4tex2Dlod: {err_s}")
            passed += 1

        # 5. Forms and coordinate widths refused by the established compiler in FP
        fp_refusals = [
            ("f4tex2Dbias", "sampler2D", "t"),
            ("f4tex2Dlod", "sampler2D", "t"),
            ("x4tex2Dbias", "sampler2D", "t"),
            ("x4tex2Dlod", "sampler2D", "t"),
            ("h4tex1Dbias", "sampler1D", "t"),
            ("h4tex1Dlod", "sampler1D", "t"),
            ("h1texCUBEbias", "samplerCUBE", "t"),
            ("h2texCUBEbias", "samplerCUBE", "t"),
            ("h3texCUBEbias", "samplerCUBE", "t"),
            ("h1texCUBElod", "samplerCUBE", "t"),
            ("h2texRECTbias", "samplerRECT", "t"),
            ("h3texRECTlod", "samplerRECT", "t"),
            ("f4tex2Dproj", "sampler2D", "t.xy"),
            ("f4tex3Dproj", "sampler3D", "t.xyz"),
            ("f4texCUBEproj", "samplerCUBE", "t.xyz"),
            ("f4texRECTproj", "samplerRECT", "t.xy"),
            ("h4tex2Dbias", "sampler2D", "t.xyz"),
            ("h4tex2Dlod", "sampler2D", "t.xy"),
        ]
        for idx, (fn, st, coord) in enumerate(fp_refusals):
            src = (
                f"float4 main(float4 t : TEXCOORD0, uniform {st} s : TEXUNIT0) : COLOR "
                f"{{ return {fn}(s, {coord}); }}\n"
            )
            rc, _, err_s, bin_p = run_compile(compiler, "sce_fp_rsx", src, tmp, f"fp_ref_{idx}_{fn}")
            refusal_status(rc, f"fp {fn}({coord})")
            if bin_p.exists():
                raise AssertionError(f"fp {fn}({coord}): refused but left container behind")
            passed += 1

        # 6. Plain functions, scalar coordinates, swizzled coordinates
        plain = [
            ("tex1Dproj", "sampler1D", "t.x", "TXP", r"s0=TEX0\.xxxx$"),
            ("tex1Dproj", "sampler1D", "t.xy", "TXP", r"s0=TEX0\.xxyy$"),
            ("tex1Dproj", "sampler1D", "t.xyz", "TXP", r"s0=TEX0\.xyyz$"),
            ("tex3Dproj", "sampler3D", "t", "TXP", r"s0=TEX0\.xyzw$"),
            ("tex3Dproj", "sampler3D", "t.y", "TXP", r"s0=TEX0\.yyyy$"),
            ("texCUBEproj", "samplerCUBE", "t", "TXP", r"s0=TEX0\.xyzw$"),
            ("f4tex2Dproj", "sampler2D", "t.y", "TXP", r"s0=TEX0\.yyyy$"),
            ("x4tex2D", "sampler2D", "t.y", "TEX", r"s0=TEX0\.yyyy$"),
        ]
        for tgt, st in (("1D", "sampler1D"), ("3D", "sampler3D"), ("CUBE", "samplerCUBE"), ("RECT", "samplerRECT")):
            for var, op in (("bias", "TXB"), ("lod", "TXL")):
                plain += [
                    (f"tex{tgt}{var}", st, "t", op, r"s0=TEX0\.xyzw s1=TEX0\.wwww$"),
                    (f"tex{tgt}{var}", st, "t.wzyx", op, r"s0=TEX0\.wzyx s1=TEX0\.xxxx$"),
                    (f"tex{tgt}{var}", st, "t.y", op, r"s0=TEX0\.yyyy s1=TEX0\.yyyy$"),
                ]
        for fn, st, coord, op, sources in plain:
            check_fp_form(compiler, tmp, fn, st, coord, 4, op, 2 if fn[0] == "x" else 0, sources)
            passed += 1
        for fn, st, coord in (("tex3Dproj", "sampler3D", "t.xyz"), ("texCUBEproj", "samplerCUBE", "t.xyz"),
                              ("tex1Dbias", "sampler1D", "t.xy"), ("texRECTlod", "samplerRECT", "t.xyz")):
            src = (f"float4 main(float4 t : TEXCOORD0, uniform {st} s : TEXUNIT0) : COLOR "
                   f"{{ return {fn}(s, {coord}); }}\n")
            rc, _, err_s, bin_p = run_compile(compiler, "sce_fp_rsx", src, tmp, f"fp_plain_ref_{fn}")
            refusal_status(rc, f"fp {fn}({coord})")
            if bin_p.exists():
                raise AssertionError(f"fp {fn}({coord}): refused but left container behind")
            passed += 1
        for fn, st in (("tex1Dproj", "sampler1D"), ("tex3Dproj", "sampler3D"), ("texCUBEproj", "samplerCUBE"),
                       ("tex3Dlod", "sampler3D"), ("texCUBElod", "samplerCUBE"), ("tex1Dbias", "sampler1D")):
            src = (f"float4 main(float4 t : POSITION, uniform {st} s : TEXUNIT0) : POSITION "
                   f"{{ return {fn}(s, t); }}\n")
            rc, _, err_s, bin_p = run_compile(compiler, "sce_vp_rsx", src, tmp, f"vp_plain_ref_{fn}")
            refusal_status(rc, f"vp {fn}")
            if bin_p.exists() or "vertex texture fetch" not in err_s:
                raise AssertionError(f"vp {fn}: no clear refusal: {err_s}")
            passed += 1

    print(f"PASS: typed_texture_forms_check ({passed} checks)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
