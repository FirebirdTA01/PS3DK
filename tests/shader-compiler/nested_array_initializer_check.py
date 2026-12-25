"""Initializers of arrays of arrays (nested-array-initializer).

Measured on the established compiler, in both stages: `float q[2][2]` takes
`{{1,2},{3,4}}` or the flat list `{1,2,3,4}`, as a local array, a file-scope
constant and a uniform's default.  Too few or too many values, and a list that
mixes rows with values, are refused.  Before this, every form was refused.

Every accepted program is evaluated.
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

from rect_matrix_check import execute_fp
from vp_binding_check import evaluate_bindings

ALL = "return float4(q[0][0],q[0][1],q[1][0],q[1][1]);"
V4 = "return q[1][0]+q[0][1]+a;"
ROWS = "{{1,2},{3,4}}"
SIXTEEN = "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16"
A = [1.0, 2.0, 3.0, 4.0]    # the value of the input a
N = [1.0, 2.0, 3.0, 4.0]
SUM = [15.0, 18.0, 21.0, 24.0]
# name, declarations, body, value
ACCEPTED = [
    ("rows", "", "float q[2][2]=%s;" % ROWS + ALL, N),
    ("flat", "", "float q[2][2]={1,2,3,4};" + ALL, N),
    ("run-time values", "", "float q[2][2]={{a.x,2},{3,a.y}};" + ALL, [1.0, 2.0, 3.0, 2.0]),
    ("run-time values, flat", "", "float q[2][2]={a.w,2,3,a.y};" + ALL, [4.0, 2.0, 3.0, 2.0]),
    ("const", "", "const float q[2][2]=%s;" % ROWS + ALL, N),
    ("int", "", "int q[2][2]={{1.7,2},{3,4}};" + ALL, N),
    ("int, flat", "", "int q[2][2]={1.7,2,3,4};" + ALL, N),
    ("half", "", "half q[2][2]=%s;" % ROWS + ALL, N),
    ("no outer size", "", "float q[][2]=%s;" % ROWS + ALL, N),
    ("trailing commas", "", "float q[2][2]={{1,2,},{3,4},};" + ALL, N),
    ("typedef", "typedef float R[2];", "R q[2]=%s;" % ROWS + ALL, N),
    ("three columns", "", "float q[2][3]={{1,2,3},{4,5,6}};return float4(q[0][2],q[1][0],q[1][1],q[1][2]);",
     [3.0, 4.0, 5.0, 6.0]),
    ("three columns, flat", "", "float q[2][3]={1,2,3,4,5,6};return float4(q[0][2],q[1][0],q[1][1],q[1][2]);",
     [3.0, 4.0, 5.0, 6.0]),
    ("vectors", "", "float4 q[2][2]={{a,a*2},{a*3,float4(1,2,3,4)}};" + V4, [6.0, 12.0, 18.0, 24.0]),
    ("vectors in braces", "", "float4 q[2][2]={{{1,2,3,4},{5,6,7,8}},{{9,10,11,12},{13,14,15,16}}};" + V4, SUM),
    ("vectors, flat rows", "", "float4 q[2][2]={{1,2,3,4,5,6,7,8},{9,10,11,12,13,14,15,16}};" + V4, SUM),
    ("vectors, flat", "", "float4 q[2][2]={%s};" % SIXTEEN + V4, SUM),
    ("variable index", "", "float q[2][2]=%s;int i=1;return float4(q[i][0],q[0][i],3,4);" % ROWS,
     [3.0, 2.0, 3.0, 4.0]),
    ("loops", "", "float q[2][2]=%s;float r=0;for(int i=0;i<2;i++)for(int j=0;j<2;j++)r=r*10+q[i][j];"
     "return float4(r,2,3,4);" % ROWS, [1234.0, 2.0, 3.0, 4.0]),
    ("order", "", "int i=0;float q[2][2]={{i++,i++},{i++,i++}};" + ALL, [0.0, 1.0, 2.0, 3.0]),
    ("write after it", "", "float q[2][2]=%s;q[1][0]=a.w;q[0][1]+=5;" % ROWS + ALL, [1.0, 7.0, 4.0, 4.0]),
    ("row as an argument", "float h(float r[2]){return r[0]*10+r[1];}",
     "float q[2][2]=%s;return float4(h(q[0]),h(q[1]),3,4);" % ROWS, [12.0, 34.0, 3.0, 4.0]),
    ("static const", "static const float q[2][2]=%s;" % ROWS, ALL, N),
    ("static const, flat", "static const float q[2][2]={1,2,3,4};", ALL, N),
    ("static const vectors", "static const float4 q[2][2]={{{1,2,3,4},{5,6,7,8}},{{9,10,11,12},{13,14,15,16}}};",
     V4, SUM),
    ("static const int", "static const int q[2][2]=%s;" % ROWS, ALL, N),
    ("static const, three dimensions", "static const float q[2][2][2]={{{1,2},{3,4}},{{5,6},{7,8}}};",
     "return float4(q[0][0][1],q[0][1][0],q[1][0][0],q[1][1][1]);", [2.0, 3.0, 5.0, 8.0]),
    ("rows, then a flat list", "static const float q[2][2][2]={{{1,2},{3,4}},{5,6,7,8}};",
     "return float4(q[0][0][0],q[0][1][1],q[1][0][0],q[1][1][1]);", [1.0, 4.0, 5.0, 8.0]),
    ("a flat list, then rows", "static const float q[2][2][2]={{1,2,3,4},{{5,6},{7,8}}};",
     "return float4(q[0][0][0],q[0][1][1],q[1][0][0],q[1][1][1]);", [1.0, 4.0, 5.0, 8.0]),
    # The list is stored after its last value: the write in it is lost.
    ("a write in the list", "", "float q[2][2]={{1,2},{(q[0][0]=9),4}};" + ALL, [1.0, 2.0, 9.0, 4.0]),
    ("a write in the flat list", "", "float q[2][2]={1,2,(q[0][0]=9),4};" + ALL, [1.0, 2.0, 9.0, 4.0]),
    ("a write in a plain list", "", "float q[2]={a.x,(q[0]=9)};return float4(q[0],q[1],3,4);", N[:1] + [9.0, 3.0, 4.0]),
    ("static const in a loop", "static const float q[2][2]=%s;" % ROWS,
     "float r=0;for(int i=0;i<2;i++)for(int j=0;j<2;j++)r=r*10+q[i][j];return float4(r,2,3,4);",
     [1234.0, 2.0, 3.0, 4.0]),
]
# file-scope uniforms: declaration, body, default of every element
DEFAULTS = [
    ("vectors", "uniform float4 q[2][2]={{{1,2,3,4},{5,6,7,8}},{{9,10,11,12},{13,14,15,16}}};", V4,
     [[4.0 * e + l + 1 for l in range(4)] for e in range(4)]),
    ("vectors, flat", "uniform float4 q[2][2]={%s};" % SIXTEEN, V4,
     [[4.0 * e + l + 1 for l in range(4)] for e in range(4)]),
    ("mixed depth", "uniform float q[2][2][2]={{{1,2},{3,4}},{5,6,7,8}};",
     "return float4(q[0][0][0],q[0][1][1],q[1][0][0],q[1][1][1]);", [[e + 1.0] for e in range(8)]),
    ("scalars", "uniform float q[2][2]=%s;" % ROWS, ALL, [[1.0], [2.0], [3.0], [4.0]]),
    ("const", "const float q[2][2]=%s;" % ROWS, ALL, [[1.0], [2.0], [3.0], [4.0]]),
]
LITTLE, MUCH, MIXED = "rows for|components for|components|elements for", "rows for|components|elements for", \
    "incompatible types"
REFUSED = [
    ("short row", "{{1},{3,4}}", LITTLE),
    ("one row", "{{1,2}}", LITTLE),
    ("short flat list", "{1,2,3}", LITTLE),
    ("long row", "{{1,2,5},{3,4}}", MUCH),
    ("three rows", "{{1,2},{3,4},{5,6}}", MUCH),
    ("long flat list", "{1,2,3,4,5}", MUCH),
    ("a row, then values", "{{1,2},3,4}", MIXED),
    ("values, then a row", "{1,2,{3,4}}", MIXED),
    ("braces round values", "{{{1},{2}},{3,4}}", "nested braces"),
    ("an empty row", "{{},{3,4}}", ""),
]


def defaults(blob):
    """{name: the default's four values} of the parameters that have one."""
    words = lambda at, n: struct.unpack_from(">%dI" % n, blob, at)
    count, first = words(12, 2)
    result = {}
    for i in range(count):
        parameter = words(first + 48 * i, 6)
        if parameter[5]:
            name = blob[parameter[4]:blob.index(b"\0", parameter[4])].decode()
            result[name] = struct.unpack_from(">4f", blob, parameter[5])
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"

        def compile_one(stage, before, body):
            nonlocal programs
            programs += 1
            src.write_text("%s\nfloat4 main(float4 a:TEXCOORD0):%s{%s}\n"
                           % (before, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
            output.unlink(missing_ok=True)
            run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            return run.returncode, output.read_bytes() if output.exists() else None, run.stdout + run.stderr

        for stage in ("fp", "vp"):
            for name, before, body, wanted in ACCEPTED:
                code, blob, text = compile_one(stage, before, body)
                if code or not blob:
                    failures.append("%s %s: refused: %s" % (stage, name, text.strip()[-300:]))
                    continue
                if stage == "fp":
                    actual = execute_fp(blob, [], inputs={"TEX%d" % i: A for i in range(10)})
                else:
                    actual, _ = evaluate_bindings(blob, {}, {"IN%d" % i: A for i in range(16)})
                if list(actual) != wanted:
                    failures.append("%s %s: value %s, expected %s" % (stage, name, list(actual), wanted))
            for name, before, body, wanted in DEFAULTS:
                code, blob, text = compile_one(stage, before, body)
                table = defaults(blob) if blob else {}
                names = ["q[%d][%d]" % (i, j) for i in range(2) for j in range(2)]
                if len(wanted) == 8:
                    names = ["%s[%d]" % (n, k) for n in names for k in range(2)]
                if code or [list(table.get(n, ()))[:len(w)] for n, w in zip(names, wanted)] != wanted:
                    failures.append("%s default, %s: %s %s" % (stage, name, table, text.strip()[-300:]))
            for place, before, body in (("local", "", "float q[2][2]=%s;"), ("static const", "static const float q[2][2]=%s;", "")):
                for name, initializer, wanted in REFUSED:
                    fill = lambda t: t % initializer if "%s" in t else t
                    code, blob, text = compile_one(stage, fill(before), fill(body) + ALL)
                    if code != 1 or blob is not None or not any(w in text for w in wanted.split("|")):
                        failures.append("%s %s, %s: exit code %d: %s" % (stage, place, name, code, text.strip()[-200:]))
            # One value for each element, two of the wrong width.
            wide = "float2 q[2][2]={float3(1,2,3),4,float3(5,6,7),8};"
            for place, before, body in (("local", "", wide), ("static const", "static const " + wide, ""),
                                        ("uniform", "uniform " + wide, "")):
                code, blob, text = compile_one(stage, before, body + "return float4(q[0][0],q[1][1]);")
                if code != 1 or blob is not None or "width of the element type" not in text:
                    failures.append("%s %s, wrong widths: exit code %d: %s" % (stage, place, code, text.strip()[-200:]))
    for failure in failures:
        print("FAIL " + failure)
    print("nested-array-initializer: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
