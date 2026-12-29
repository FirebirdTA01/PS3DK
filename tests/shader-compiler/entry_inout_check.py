#!/usr/bin/env python3
"""An `inout` parameter of the entry function starts as its input.

Measured on the established compiler: components that the program does not
write leave with the input's value, and the parameter record is that of the
input, referenced when the input is read.  Reads of the input were refused,
and a write to some components left the others without a value.
"""
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import fp_eval
import vp_pow_vector_check as vp_eval

INPUT = [1.5, -2.25, 3.75, -4.5]


def lanes(**new):
    return lambda a: [new.get("xyzw"[i], a[i]) for i in range(4)]


# (name, body, output from the input, is the input read)
CASES = [
    ("two lanes", "a.xy = float2(3, 4);", lanes(x=3, y=4), True),
    ("one lane", "a.x = 3;", lanes(x=3), True),
    ("two lanes, return", "a.xy = float2(3, 4); return;", lanes(x=3, y=4), True),
    ("code after a return", "a.xy = float2(3, 4); if (true) return; a = 5;", lanes(x=3, y=4), True),
    ("whole", "a = a * 2;", lambda a: [2 * v for v in a], True),
    ("own lane", "a.x = a.x * 2;", lambda a: [2 * a[0]] + a[1:], True),
    ("swapped lanes", "a.xy = a.yx;", lambda a: [a[1], a[0]] + a[2:], True),
    ("read after write", "a.x = 3; a.y = a.x + 1;", lanes(x=3, y=4), True),
    ("compound", "a.xy += float2(1, 1);", lambda a: [a[0] + 1, a[1] + 1] + a[2:], True),
    ("lane, then whole", "a.x = 3; a = a * 2;", lambda a: [6] + [2 * v for v in a[1:]], True),
    ("whole, then lane", "a = a * 2; a.x = 3;", lambda a: [3] + [2 * v for v in a[1:]], True),
    ("run-time condition", "if (a.x > 0) a.y = 9;", lanes(y=9), True),
    ("run-time arms", "if (a.x < 0) a = a * 2; else a = a * 3;", lambda a: [3 * v for v in a], True),
    ("index", "a[1] = 9;", lanes(y=9), True),
    ("loop", "for (int i = 0; i < 2; i++) a.x += 1;", lambda a: [a[0] + 2] + a[1:], True),
    ("helper", "h(a);", lanes(y=8), True),
    ("constant", "a = 5;", lambda a: [5] * 4, False),
]
# (stage, semantic, input key, output number, second output, input resource)
PLACES = [("vp", "POSITION", 0, 0, "", 0x841), ("vp", "TEXCOORD0", 8, 7, "POSITION", 0x849),
          ("vp", "COLOR0", 3, 1, "POSITION", 0x844), ("fp", "COLOR", "COL0", 0, "", 0xAC5),
          ("fp", "COLOR1", "COL1", 1, "COLOR0", 0xAC6)]
# (stage, source, text of the refusal).  C numbers are those of the established
# compiler; the others are accepted there and not implemented here.  A known
# name in the wrong place is refused here with our own text ("cannot be used
# for an input" / "... an output"), not with a C number.
REFUSED = [
    ("vp", "void main(inout float4 a : NORMAL, out float4 q : POSITION) { q = a; }", "cannot be used for an output"),
    ("vp", "void main(inout float4 a : ATTR0, out float4 q : POSITION) { q = a; }", "cannot be used for an output"),
    ("vp", "void main(inout float a : FOG, out float4 q : POSITION) { q = a; }", "cannot be used for an input"),
    ("vp", "void main(inout float4 a : TEXCOORD8, out float4 q : POSITION) { q = a; }", "has a number that is too large"),
    ("vp", "void main(inout float4 a : COLOR2, out float4 q : POSITION) { q = a; }", "has a number that is too large"),
    ("fp", "void main(inout float4 a : TEXCOORD0, out float4 q : COLOR0) { q = a; }", "cannot be used for an output"),
    ("fp", "void main(inout float4 a : WPOS, out float4 q : COLOR0) { q = a; }", "cannot be used for an output"),
    ("fp", "void main(inout float a : DEPTH, out float4 q : COLOR0) { q = 1; a = 0.5; }", "cannot be used for an input"),
    ("fp", "void main(inout float4 a : COLOR2, out float4 q : COLOR0) { q = a; }", "has a number that is too large"),
    ("vp", "void main(inout float4 a : POSITION, out float4 b : POSITION) { a = 1; b = 2; }", "C5121"),
    ("vp", "void main(out float4 a : POSITION, out float4 b : HPOS) { a = 1; b = 2; }", "C5121"),
    ("vp", "float4 main(out float4 a : POSITION) : POSITION { a = 1; return 2; }", "C5121"),
    ("vp", "void main(out float4 a : TEXCOORD0, out float4 b : TEX0, out float4 q : POSITION) { q = 1; a = 1; }", "C5121"),
    # Other names of the same vertex output.  The established compiler refuses these names as outputs.
    ("vp", "void main(inout float4 a : COLOR0, out float4 b : DIFFUSE, out float4 p : POSITION) { p = 1; a += 1; b = 2; }", "cannot be used for an output"),
    ("vp", "void main(out float4 b : SPECULAR, inout float4 a : COLOR1, out float4 p : POSITION) { p = 1; b = 2; a += 1; }", "cannot be used for an output"),
    ("vp", "void main(inout float4 a : COLOR0, out float4 b : COLOR2, out float4 p : POSITION) { p = 1; a += 1; b = 2; }", "has a number that is too large"),
    ("vp", "void main(out float4 b : COL3, out float4 p : POSITION) { p = 1; b = 2; }", "has a number that is too large"),
    ("vp", "void main(inout float4 a : POSITION, out float4 b : POSITION1) { a += 1; b = 2; }", "has a number that is too large"),
    ("vp", "float4 main(inout float4 a : POSITION) : HPOS1 { a += 1; return 2; }", "has a number that is too large"),
    ("fp", "void main(inout float4 a : COLOR0, inout float4 b : COL0) { a = 1; }", "C5121"),
    ("fp", "void main(out float4 a : COLOR0, out float4 b : COLOR0) { a = 1; b = 2; }", "C5121"),
    ("fp", "void main(inout float4 a) { a *= 0.5; }", "implicit-output-binding"),
    ("fp", "void main(inout float4 a) { a.x = 2; }", "implicit-output-binding"),
    ("fp", "void main(inout float4 a, inout float4 b) { a = 1; b = 2; }", "implicit-output-binding"),
    ("fp", "void main(inout float4 a, out float4 o : COLOR0) { o = 1; a = 2; }", "implicit-output-binding"),
    # Every member of a struct the entry returns or has as an `out` parameter
    # counts like a plain output, nested structs too, written or not; all share
    # one set with the return value and the plain `out` parameters.
    ("vp", "struct S{float4 p:POSITION;float4 q:POSITION;};S main(float4 z:POSITION){S r;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;float4 q:POSITION;};S main(float4 z:POSITION){S r;r.p=z;return r;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;float4 q:TEXCOORD0;float4 t:TEXCOORD0;};S main(float4 z:POSITION){S r;r.p=z;r.q=z+1;r.t=z+2;return r;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;float4 q:POSITION;};void main(float4 z:POSITION,out S r){r.p=z;r.q=z+1;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;float4 q:POSITION;};void main(float4 z:POSITION,out S r){r.p=z;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;};float4 main(float4 z:POSITION,out S r):POSITION{r.p=z;return z+1;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;};S main(float4 z:POSITION,out float4 k:POSITION){S r;r.p=z;k=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;};struct T{float4 q:POSITION;};void main(float4 z:POSITION,out S r,out T t){r.p=z;t.q=z+1;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;};S main(float4 z:POSITION,out float4 k:POSITION){S r;r.p=z;return r;}", "C5121"),
    ("vp", "struct I{float4 q:POSITION;};struct S{float4 p:POSITION;I n;};S main(float4 z:POSITION){S r;r.p=z;r.n.q=z+1;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COLOR;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COLOR;};S main(float4 z:TEXCOORD0){S r;r.p=z;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COLOR1;float4 t:COLOR1;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.q=z+1;r.t=z+2;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COLOR;};void main(float4 z:TEXCOORD0,out S r){r.p=z;r.q=z+1;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COLOR;};void main(float4 z:TEXCOORD0,out S r){r.p=z;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;};float4 main(float4 z:TEXCOORD0,out S r):COLOR{r.p=z;return z+1;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;};S main(float4 z:TEXCOORD0,out float4 k:COLOR){S r;r.p=z;k=z+1;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;};struct T{float4 q:COLOR;};void main(float4 z:TEXCOORD0,out S r,out T t){r.p=z;t.q=z+1;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;};S main(float4 z:TEXCOORD0,out float4 k:COLOR){S r;r.p=z;return r;}", "C5121"),
    ("fp", "struct I{float4 q:COLOR;};struct S{float4 p:COLOR;I n;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.n.q=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;float4 q:HPOS;};S main(float4 z:POSITION){S r;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 p:POSITION;float4 q:POSITION0;};S main(float4 z:POSITION){S r;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 o:POSITION;float4 p:COLOR;float4 q:COLOR0;};S main(float4 z:POSITION){S r;r.o=z;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 o:POSITION;float4 p:COLOR0;float4 q:COL0;};S main(float4 z:POSITION){S r;r.o=z;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 o:POSITION;float4 p:TEXCOORD3;float4 q:TEX3;};S main(float4 z:POSITION){S r;r.o=z;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("vp", "struct S{float4 o:POSITION;float p:FOG;float q:FOGC;};S main(float4 z:POSITION){S r;r.o=z;r.p=z.x;r.q=z.x+1;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COLOR0;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COL;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.q=z+1;return r;}", "C5121"),
    ("fp", "struct S{float4 p:COLOR1;float4 q:COL1;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.q=z+1;return r;}", "C5121"),
]
# An input may share the semantic of an `inout`, and different outputs are free.
ACCEPTED = [
    ("vp", "void main(in float4 a : POSITION, inout float4 b : POSITION) { b = a * b; }"),
    ("fp", "void main(in float4 a : COLOR0, inout float4 b : COLOR0) { b = a * b; }"),
    ("fp", "void main(inout float4 a) { a = 2; }"),
    ("fp", "void main(inout float4 a, out float d : DEPTH) { a = 2; d = 0.5; }"),
    ("vp", "float4 main(out float c : PSIZE, out float d : FOG, out float4 e : BCOL0, out float4 f : COLOR0) : POSITION "
           "{ c = 1; d = 2; e = 3; f = 4; return 3; }"),
    ("vp", "struct S{float4 p:POSITION;float4 q:TEXCOORD0;};S main(float4 z:POSITION){S r;r.p=z;r.q=z+1;return r;}"),
    ("vp", "struct S{float4 p:POSITION;float4 q:POSITION;};float4 main(S r):POSITION{return r.p+r.q;}"),
    ("vp", "struct S{float4 p:POSITION;};float4 main(S r,float4 k:POSITION):POSITION{return r.p+k;}"),
    ("fp", "struct S{float4 p:COLOR;float4 q:COLOR1;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.q=z+1;return r;}"),
    ("fp", "struct S{float4 p:TEXCOORD0;float4 q:TEXCOORD0;};float4 main(S r):COLOR{return r.p+r.q;}"),
    ("fp", "struct S{float4 p:TEXCOORD0;};float4 main(S r,float4 k:TEXCOORD0):COLOR{return r.p+k;}"),
    ("vp", "struct S{float4 o:POSITION;float4 p:TEXCOORD0;float4 q:TEXCOORD1;};S main(float4 z:POSITION){S r;r.o=z;r.p=z;r.q=z+1;return r;}"),
    ("fp", "struct S{float4 p:COLOR0;float4 q:COLOR1;};S main(float4 z:TEXCOORD0){S r;r.p=z;r.q=z+1;return r;}"),
]
NESTED = [
    "struct I { float4 t; }; struct S { I n; }; "
    "float4 main(float4 z : TEXCOORD0, out S a, out S b) : COLOR { a.n.t = z; b.n.t = z + 1; return z; }",
    "struct I { float4 t; }; struct S { I n; }; "
    "void main(float4 z : TEXCOORD0, out float4 c : COLOR, out S a, out S b) { b.n.t = z; a.n.t = z + 1; c = z; }",
]
TYPES = [("float4", 4), ("half4", 4), ("float3", 3), ("float2", 2)]


def records(blob):
    """(resource, direction, referenced) of the parameter a."""
    count, start = struct.unpack_from(">2I", blob, 12)
    for i in range(count):
        p = struct.unpack_from(">12I", blob, start + 48 * i)
        if blob[p[4]:blob.index(b"\0", p[4])] == b"a":
            return p[1], p[8], p[10]
    return None


def slots(blob):
    """(name, resource) of the members of a and b."""
    count, start = struct.unpack_from(">2I", blob, 12)
    for i in range(count):
        p = struct.unpack_from(">12I", blob, start + 48 * i)
        name = blob[p[4]:blob.index(b"\0", p[4])].decode()
        if name[:2] in ("a.", "b."):
            yield name, p[1]


def main():
    if len(sys.argv) != 2:
        print("usage: entry_inout_check.py <rsx-cg-compiler>", file=sys.stderr)
        return 2
    assert fp_eval.self_test()
    vp_eval.predication_selftest()
    # The evaluators refuse unwritten lanes, so keep the loads of 0.
    env = dict(os.environ, RSX_FP_ZERO_LOADS="0")
    passed = failed = 0
    with tempfile.TemporaryDirectory(prefix="entry_inout_") as td:
        cg, out = pathlib.Path(td, "s.cg"), pathlib.Path(td, "s.bin")
        for stage, semantic, key, number, second, resource in PLACES:
            for vtype, n in TYPES:
                for name, body, want, read in CASES:
                    other = f", out float4 p : {second}" if second else ""
                    cg.write_text(f"void h(inout {vtype} v) {{ v.y = 8; }}\n"
                                  f"void main(inout {vtype} a : {semantic}{other}) {{ {'p = 1; ' if second else ''}{body} }}\n",
                                  encoding="ascii")
                    out.unlink(missing_ok=True)
                    r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                                       capture_output=True, text=True, timeout=30, env=env)
                    problem = None
                    if r.returncode or not out.is_file():
                        problem = f"rc={r.returncode} {r.stderr.strip()[:160]}"
                    else:
                        blob = out.read_bytes()
                        try:
                            if stage == "vp":
                                got = vp_eval.evaluate(blob, {}, inputs={key: list(INPUT)}, binary32=True, predication=True).get(number)
                            else:
                                got = fp_eval.evaluate(blob, {key: list(INPUT)}, out_lanes=tuple(range(n)), color=number)
                        except (fp_eval.Unmodelled, fp_eval.UndefinedValue, vp_eval.UndefinedValue) as exc:
                            got, problem = None, f"{type(exc).__name__}: {exc}"
                        expected = want(list(INPUT))[:n]
                        if problem is None and (not got or None in got[:n] or
                                                not all(abs(g - w) <= 1e-3 for g, w in zip(got[:n], expected))):
                            problem = f"got={got} want={expected}"
                        record = records(blob)
                        # Of a float2 whose lanes are all replaced one by one, the
                        # input counts as read here and not there.
                        if problem is None and (record is None or record[:2] != (resource, 0x1001) or
                                                (record[2] != int(read) and not (n == 2 and expected == [3, 4]))):
                            problem = f"record={record}, want resource {resource:#x}, input, referenced={int(read)}"
                    if problem:
                        failed += 1
                        print(f"FAIL {stage} {semantic} {vtype} {name}: {problem}", file=sys.stderr)
                    else:
                        passed += 1
        # Two parameters of one struct type, its inner struct without a semantic: two slots.
        for source in NESTED:
            cg.write_text(source + "\n", encoding="ascii")
            out.unlink(missing_ok=True)
            r = subprocess.run([sys.argv[1], "-p", "sce_fp_rsx", "--emit-container", str(out), str(cg)],
                               capture_output=True, text=True, timeout=30)
            got = sorted(slots(out.read_bytes())) if r.returncode == 0 and out.is_file() else r.stderr.strip()[:160]
            if got == [("a.n.t", 0xac6), ("b.n.t", 0xac7)]:
                passed += 1
            else:
                failed += 1
                print(f"FAIL fp {source}: {got}")
        for stage, source, text in REFUSED + [(s, c, None) for s, c in ACCEPTED]:
            cg.write_text(source, encoding="ascii")
            out.unlink(missing_ok=True)
            r = subprocess.run([sys.argv[1], "-p", f"sce_{stage}_rsx", "--emit-container", str(out), str(cg)],
                               capture_output=True, text=True, timeout=30, env=env)
            if (r.returncode == 0 and out.is_file()) if text is None else \
                    (r.returncode == 1 and not out.exists() and text in r.stderr):
                passed += 1
            else:
                failed += 1
                print(f"FAIL {stage} {source}: rc={r.returncode}, want {text or 'accepted'}: {r.stderr.strip()[:160]}",
                      file=sys.stderr)
    print(f"entry-inout: {passed}/{passed + failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
