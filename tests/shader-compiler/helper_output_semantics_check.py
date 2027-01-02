"""The `out` and `inout` parameters of a helper function are not shader outputs.

A semantic on such a parameter means nothing: only the parameters and the return
value of the entry function are outputs of the shader (measured on the
established compiler).  Each row compiles the same program twice, with the
semantics on the helper and without them.  Both must give the same microcode and
the same parameter list.

usage: helper_output_semantics_check.py <compiler>     exits 1 on any mismatch
"""

import os
import re
import struct
import subprocess
import sys
import tempfile

# (row, profile, source); @NAME@ is a semantic that the second program lacks.
ROWS = [
    ("depth", "fp", "void f(out float a@DEPTH@){a=0.5;} "
     "float4 main(float4 p:TEXCOORD0):COLOR{float t;f(t);return t+p;}"),
    ("color1", "fp", "void f(out float4 a@COLOR1@){a=float4(1,0,0,1);} "
     "float4 main(float4 p:TEXCOORD0):COLOR{float4 t;f(t);return t+p;}"),
    ("same_as_return", "fp", "void f(out float4 a@COLOR@){a=float4(1,0,0,1);} "
     "float4 main(float4 p:TEXCOORD0):COLOR{float4 t;f(t);return t+p;}"),
    ("same_as_out", "fp", "void f(out float4 a@COLOR@){a=float4(1,0,0,1);} "
     "void main(float4 p:TEXCOORD0,out float4 o:COLOR){float4 t;f(t);o=t+p;}"),
    ("after_out", "fp", "void f(out float4 a@COLOR@){a=float4(1,0,0,1);} "
     "void main(float4 p:TEXCOORD0,out float4 o:COLOR,out float4 q:COLOR1){o=p;float4 t;f(t);q=t;}"),
    ("out_and_return", "fp", "void f(out float4 a@COLOR1@){a=float4(1,0,0,1);} "
     "float4 main(float4 p:TEXCOORD0,out float d:DEPTH):COLOR{float4 t;f(t);d=p.x;return t+p;}"),
    ("other_return", "fp", "void f(out float4 a@COLOR1@){a=float4(1,0,0,1);} "
     "float main(float4 p:TEXCOORD0,out float4 c:COLOR):DEPTH{float4 t;f(t);c=t+p;return p.x;}"),
    ("swizzle", "fp", "void f(out float4 a@COLOR1@){a=float4(0,0,0,1);a.xy=float2(1,2);} "
     "float4 main(float4 p:TEXCOORD0):COLOR{float4 t;f(t);return t+p;}"),
    ("swizzle_same", "fp", "void f(inout float4 a@COLOR@){a.x=2;} "
     "float4 main(float4 p:TEXCOORD0):COLOR{float4 t=p;f(t);return t;}"),
    ("inout", "fp", "void f(inout float4 a@COLOR1@){a=a*2;} "
     "float4 main(float4 p:TEXCOORD0):COLOR{float4 t=p;f(t);return t;}"),
    ("nested", "fp", "void g(out float a@DEPTH@){a=0.5;} void f(out float4 b@COLOR1@){float t;g(t);b=t;} "
     "float4 main(float4 p:TEXCOORD0):COLOR{float4 t;f(t);return t+p;}"),
    ("same_name", "fp", "void f(out float4 o@COLOR1@){o=float4(1,0,0,1);} "
     "void main(float4 p:TEXCOORD0,out float4 o:COLOR){float4 t;f(t);o=t+p;}"),
    ("into_out", "fp", "void f(float4 p,out float4 a@COLOR1@){a=p*2;} "
     "void main(float4 p:TEXCOORD0,out float4 o:COLOR){f(p,o);}"),
    ("struct", "fp", "struct S{float4 c@COLOR1@;float d@DEPTH@;}; void f(out S s){s.c=float4(1,0,0,1);s.d=0.5;} "
     "float4 main(float4 p:TEXCOORD0):COLOR{S s;f(s);return s.c+p*s.d;}"),
    ("vp_texcoord", "vp", "void f(out float4 a@TEXCOORD1@){a=float4(1,0,0,1);} "
     "void main(float4 p:POSITION,out float4 o:POSITION){float4 t;f(t);o=p+t;}"),
    ("vp_position", "vp", "void f(out float4 a@POSITION@){a=float4(1,0,0,1);} "
     "void main(float4 p:POSITION,out float4 o:POSITION){o=p;float4 t;f(t);o+=t;}"),
    ("vp_return", "vp", "void f(out float4 a@TEXCOORD1@){a=float4(1,0,0,1);} "
     "float4 main(float4 p:POSITION,out float4 o:POSITION):TEXCOORD0{float4 t;f(t);o=p;return t+p;}"),
]


def build(compiler, folder, profile, source):
    src = os.path.join(folder, "row.cg")
    out = os.path.join(folder, "row.bin")
    with open(src, "w", encoding="ascii") as f:
        f.write(source + "\n")
    if os.path.exists(out):
        os.remove(out)
    run = subprocess.run(
        [compiler, "-p", "sce_%s_rsx" % profile, "--emit-container", out, src],
        capture_output=True, text=True, timeout=60)
    if run.returncode:
        return None
    with open(out, "rb") as f:
        return f.read()


def content(blob):
    """The microcode, and (name, type, resource, direction, isReferenced) of each record."""
    def text(offset):
        return blob[offset:blob.index(0, offset)].decode("latin1") if offset else ""
    count, start = struct.unpack_from(">2I", blob, 12)
    size, offset = struct.unpack_from(">2I", blob, 24)
    records = []
    for i in range(count):
        w = struct.unpack_from(">12I", blob, start + 48 * i)
        records.append((text(w[4]), w[0], w[1], w[8], w[10]))
    return blob[offset:offset + size], records


def main():
    compiler = sys.argv[1]
    failed = 0
    with tempfile.TemporaryDirectory() as folder:
        for name, profile, source in ROWS:
            named = build(compiler, folder, profile, re.sub(r"@(\w+)@", r":\1", source))
            plain = build(compiler, folder, profile, re.sub(r"@(\w+)@", "", source))
            if named is None or plain is None:
                problem = "was refused (with semantics: %s, without: %s)" % (named is None, plain is None)
            else:
                (code, records), (want_code, want) = content(named), content(plain)
                assert want_code and want, "empty container"
                problem = "" if code == want_code and records == want else (
                    "microcode %s\n  want %s\n  got  %s" % (
                        "equal" if code == want_code else "differs", want, records))
            if problem:
                failed += 1
                print("FAIL %s %s" % (name, problem))
    print("helper output semantics: %d programs, %d failed" % (len(ROWS), failed))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
