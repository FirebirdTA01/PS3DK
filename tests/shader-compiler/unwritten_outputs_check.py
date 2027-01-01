#!/usr/bin/env python3
"""isReferenced of outputs a program does not write.

The container lists every output parameter. Its isReferenced word is 1 when the
program writes the output and 0 when it does not. What counts is decided after
constant conditions are resolved and helper calls are in place, and before
writes of a constant 0 are dropped: a write in `if (0)`, after `return` or in a
loop that never runs does not count, a write of 0 does.

The wanted values were measured on the established compiler. The rows with
another spelling of a semantic, without a semantic and with a matrix are there
because a write is found by its semantic: a written output must stay 1.

usage: unwritten_outputs_check.py <compiler>     exits 1 on any mismatch
"""

import os
import struct
import subprocess
import sys
import tempfile

CG_OUT = 4098

# (name, profile, source, {semantic: wanted isReferenced})
CASES = [
    ("a", "fp", """
float4 main(float4 color : COLOR0, out float4 color1 : COLOR1) : COLOR0
{
    return color;
}
""", {"COLOR1": 0}),
    ("b2", "fp", """
void main(float4 a : TEXCOORD0, out float4 c0 : COLOR0, out float4 c1 : COLOR1)
{
    c1 = a;
}
""", {"COLOR0": 0, "COLOR1": 1}),
    ("c", "fp", """
float4 main(float4 color : COLOR0, out float depth : DEPTH) : COLOR0
{
    return color;
}
""", {"DEPTH": 0}),
    ("d", "fp", """
float4 main(float4 color : COLOR0, out float4 color1 : COLOR1) : COLOR0
{
    color1 = float4(0.0, 0.0, 0.0, 0.0);
    return color;
}
""", {"COLOR1": 1}),
    ("e", "fp", """
float4 main(float4 color : COLOR0, out float4 color1 : COLOR1) : COLOR0
{
    color1 = float4(1.0, 1.0, 1.0, 1.0);
    return color;
}
""", {"COLOR1": 1}),
    ("g", "fp", """
float4 main(float4 color : COLOR0, out float4 color1 : COLOR1) : COLOR0
{
    if (0)
    {
        color1 = float4(0.0, 1.0, 0.0, 1.0);
    }
    return color;
}
""", {"COLOR1": 0}),
    ("h", "fp", """
float4 main(float4 color : COLOR0, out float4 color1 : COLOR1) : COLOR0
{
    color1.x = 1.0;
    return color;
}
""", {"COLOR1": 1}),
    ("i", "fp", """
void write_out(out float4 c)
{
    c = float4(0.0, 0.0, 1.0, 1.0);
}

float4 main(float4 color : COLOR0, out float4 color1 : COLOR1) : COLOR0
{
    write_out(color1);
    return color;
}
""", {"COLOR1": 1}),
    ("l", "fp", """
struct Result
{
    float4 color0;
    float4 color1;
};

void fill(out Result r)
{
    r.color0 = float4(1.0, 0.0, 0.0, 1.0);
}

float4 main(float4 color : COLOR0, out float4 color1 : COLOR1) : COLOR0
{
    Result r;
    fill(r);
    color1 = r.color0;
    return color;
}
""", {"COLOR1": 1}),
    ("o", "vp", """
float4 main(float4 position : POSITION, out float4 texcoord0 : TEXCOORD0) : POSITION
{
    return position;
}
""", {"TEXCOORD0": 0}),
    ("p", "fp", """
void main(float4 a : TEXCOORD0, out float4 c0 : COLOR0, out float4 c1 : COLOR1)
{
    c0 = a;
    c1.x = 0;
}
""", {"COLOR1": 1}),
    ("q", "fp", """
void main(float4 a : TEXCOORD0, out float4 c0 : COLOR0, out float d : DEPTH)
{
    c0 = a;
    d = 0;
}
""", {"DEPTH": 1}),
    ("k2", "fp", """
struct R
{
    float4 c0 : COLOR0;
    float4 c1 : COLOR1;
};

R main(float4 a : TEXCOORD0)
{
    R r;
    r.c0 = a;
    return r;
}
""", {"COLOR0": 1, "COLOR1": 0}),
    ("after_return", "fp", """
void main(float4 a : TEXCOORD0, out float4 c0 : COLOR0, out float4 c1 : COLOR1)
{
    c0 = a;
    return;
    c1 = a;
}
""", {"COLOR0": 1, "COLOR1": 0}),
    ("loop_never_runs", "fp", """
void main(float4 a : TEXCOORD0, out float4 c0 : COLOR0, out float4 c1 : COLOR1)
{
    c0 = a;
    for (int i = 0; i < 0; i++)
        c1 = a;
}
""", {"COLOR0": 1, "COLOR1": 0}),
    ("vertex_always_false_if", "vp", """
void main(float4 p : POSITION, out float4 o : POSITION, out float4 t : TEXCOORD3)
{
    o = p;
    if (0)
        t = p;
}
""", {"POSITION": 1, "TEXCOORD3": 0}),
    ("vertex_zero", "vp", """
void main(float4 p : POSITION, out float4 o : POSITION, out float4 t : TEXCOORD3)
{
    o = p;
    t = 0;
}
""", {"POSITION": 1, "TEXCOORD3": 1}),
    ("other_spelling", "fp", """
void main(float4 a : TEXCOORD0, out float4 c0 : COL, out float4 c1 : color1, out float d : DEPTH0)
{
    c0 = a;
    c1 = a * 2;
    d = a.x;
}
""", {"COLOR0": 1, "COLOR1": 1, "DEPTH": 1}),
    ("no_semantic", "fp", """
void main(float4 a : TEXCOORD0, out float4 c0, out float4 c1)
{
    c0 = a;
    c1 = a * 2;
}
""", {"COLOR0": 1, "COLOR1": 1}),
    ("vertex_hpos_lower_texcoord", "vp", """
void main(float4 p : POSITION, out float4 o : HPOS, out float2 t : texcoord7)
{
    o = p;
    t = p.xy;
}
""", {"POSITION": 1, "TEXCOORD7": 1}),
    ("vertex_no_semantic", "vp", """
void main(float4 p : POSITION, out float4 o : POSITION, out float4 t, out float2 u)
{
    o = p;
    t = p;
    u = p.xy;
}
""", {"POSITION": 1, "TEXCOORD0": 1, "TEXCOORD1": 1}),
    ("vertex_matrix", "vp", """
void main(float4 p : POSITION, uniform float4x4 m, out float4 o : POSITION, out float4x4 t : TEXCOORD1)
{
    o = p;
    t = m;
}
""", {"POSITION": 1, "TEXCOORD1": 1, "TEXCOORD2": 1, "TEXCOORD4": 1}),
    ("vertex_struct_in_unwritten", "vp", """
struct V { float4 p : POSITION; };
void main(V v, out float4 o : POSITION, out float2 t : TEXCOORD3)
{
    o = v.p;
}
""", {"POSITION": 1, "TEXCOORD3": 0}),
    ("vertex_struct_in_written", "vp", """
struct V { float4 p : POSITION; };
void main(V v, out float4 o : POSITION, out float2 t : TEXCOORD3)
{
    o = v.p;
    t = v.p.xy;
}
""", {"POSITION": 1, "TEXCOORD3": 1}),
    ("vertex_struct_in_matrix", "vp", """
struct V { float4 p : POSITION; };
void main(V v, uniform float4x4 m, out float4 o : POSITION, out float4x4 t : TEXCOORD1)
{
    o = v.p;
    t = m;
}
""", {"POSITION": 1, "TEXCOORD1": 1, "TEXCOORD2": 1, "TEXCOORD4": 1}),
    ("vertex_struct_out_beside_out", "vp", """
struct R { float4 o : POSITION; float4 c : TEXCOORD0; };
void main(float4 p : POSITION, out R r, out float2 t : TEXCOORD3)
{
    r.o = p;
    r.c = p;
}
""", {"POSITION": 1, "TEXCOORD0": 1, "TEXCOORD3": 0}),
    ("struct_result_beside_out", "fp", """
struct R { float4 c : COLOR; };
R main(float4 a : TEXCOORD0, out float d : DEPTH, out float4 e : COLOR1)
{
    R r;
    r.c = a;
    e = a;
    return r;
}
""", {"COLOR0": 1, "COLOR1": 1, "DEPTH": 0}),
]

SEMANTIC_RESOURCE = {
    "COLOR0": 2757, "COLOR1": 2758, "COLOR2": 2759, "COLOR3": 2760,
    "DEPTH": 2933, "POSITION": 2243,
    "TEXCOORD0": 3220, "TEXCOORD1": 3221, "TEXCOORD2": 3222, "TEXCOORD3": 3223,
    "TEXCOORD4": 3224, "TEXCOORD7": 3227,
}


def compile_one(compiler, work_dir, name, profile, src):
    ext = "fcg" if profile == "fp" else "vcg"
    cg_path = os.path.join(work_dir, name + "." + ext)
    out_ext = "fpo" if profile == "fp" else "vpo"
    out_path = os.path.join(work_dir, name + "." + out_ext)
    with open(cg_path, "w", encoding="utf-8") as fh:
        fh.write(src)
    proc = subprocess.run(
        [compiler, "-p", "sce_fp_rsx" if profile == "fp" else "sce_vp_rsx",
         "--emit-container", out_path, cg_path],
        capture_output=True, text=True,
    )
    if proc.returncode != 0:
        raise RuntimeError("compile failed for %s: %s" % (name, proc.stderr.strip() or proc.stdout.strip()))
    with open(out_path, "rb") as fh:
        return fh.read()


def out_params(blob):
    """Return {resource: isReferenced} for the OUT parameters of a container."""
    (_profile, _rev, _total, nparams, header_size,
     _program_off, _ucode_size, _ucode_off) = struct.unpack_from(">8I", blob, 0)
    result = {}
    for pi in range(nparams):
        poff = header_size + pi * 48
        (_ptype, _pres, _pvar, _pres_idx, _pname_off, _pdef, _pemb,
         _psem_off, pdir, _pno, pisref, _pissh) = struct.unpack_from(
            ">IIIIIIIIIiII", blob, poff)
        if pdir != CG_OUT:
            continue
        result[_pres] = pisref
    return result


def main(argv):
    if len(argv) < 2:
        print("usage: unwritten_outputs_check.py <compiler>", file=sys.stderr)
        return 2
    compiler = argv[1]
    failures = []
    with tempfile.TemporaryDirectory(prefix="unwritten-outputs-") as work_dir:
        for name, profile, src, wanted in CASES:
            try:
                blob = compile_one(compiler, work_dir, name, profile, src)
            except RuntimeError as exc:
                failures.append("%s: %s" % (name, exc))
                continue
            got = out_params(blob)
            for semantic, want in wanted.items():
                res = SEMANTIC_RESOURCE[semantic]
                found = got.get(res)
                if found != want:
                    failures.append("%s: %s isReferenced=%s, wanted %s" % (name, semantic, found, want))
    if failures:
        for f in failures:
            print("FAIL %s" % f)
        print("unwritten_outputs_check: %d failure(s)" % len(failures))
        return 1
    print("unwritten_outputs_check: %d case(s) pass" % len(CASES))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
