"""Arrays of arrays as inputs and uniforms (nested-array-input).

Measured on the established compiler, in both stages: `float4 v[2][3]` is six
inputs or uniforms `v[0][0]`..`v[1][2]`, each with its own entry in the
parameter table; only the elements that are read take a slot, in that order.

Before this, the table held `v[0]` and `v[1]`, and `v[1][2]` read lane z of the
second one into every lane, without a message.

Every program runs with a different value in every slot.  Rows, whole arrays
and struct members of this kind are refused by name.
"""
import argparse
import re
import struct
import subprocess
import tempfile
from pathlib import Path

from implicit_input_array_check import ATTR, NONE, TEX, records, slot_value
from rect_matrix_check import execute_fp
from vp_binding_check import evaluate_bindings
from vp_pow_vector_check import evaluate

# name, declarations, parameters after `float4 a : TEXCOORD0`, body, all
# element names, the elements read, value from (a, element values)
F4 = ["v[%d][%d]" % (i, j) for i in range(2) for j in range(2)]
F6 = ["v[%d][%d]" % (i, j) for i in range(2) for j in range(3)]
F8 = ["v[%d][%d][%d]" % (i, j, k) for i in range(2) for j in range(2) for k in range(2)]
INPUTS = [
    ("one element", "", "float4 v[2][2]", "return a+v[1][0];", F4, ["v[1][0]"], lambda a, v: a + v["v[1][0]"]),
    ("three columns", "", "float4 v[2][3]", "return a+v[1][2]*2+v[0][1];", F6, ["v[0][1]", "v[1][2]"],
     lambda a, v: a + v["v[1][2]"] * 2 + v["v[0][1]"]),
    ("three dimensions", "", "float4 v[2][2][2]", "return a+v[1][0][1]*2+v[0][1][1];", F8, ["v[0][1][1]", "v[1][0][1]"],
     lambda a, v: a + v["v[1][0][1]"] * 2 + v["v[0][1][1]"]),
    ("typedef", "typedef float4 R[3];\n", "R v[2]", "return a+v[1][2]*2+v[0][1];", F6, ["v[0][1]", "v[1][2]"],
     lambda a, v: a + v["v[1][2]"] * 2 + v["v[0][1]"]),
    ("float index", "", "float4 v[2][2]", "return a+v[1.7][0.2];", F4, ["v[1][0]"], lambda a, v: a + v["v[1][0]"]),
    ("constant names", "static const int K=1;\n", "float4 v[2][2]", "const int z=0;return a+v[K][z];", F4, ["v[1][0]"],
     lambda a, v: a + v["v[1][0]"]),
    ("loops", "", "float4 v[2][2]",
     "float4 r=a;for(int i=0;i<2;i++)for(int j=0;j<2;j++)r+=v[i][j]*(i*2+j+1);return r;", F4, F4,
     lambda a, v: a + sum(v[n] * (k + 1) for k, n in enumerate(F4))),
    ("variable", "", "float4 v[2][2]", "int j=0;float4 r=v[1][j++];return a+r*2+j;", F4, ["v[1][0]"],
     lambda a, v: a + v["v[1][0]"] * 2 + 1),
    ("step in index", "", "float4 v[2][2]", "int i=0;float4 r=v[i++][i];return a+r*2+v[i][0];", F4, ["v[0][1]", "v[1][0]"],
     lambda a, v: a + v["v[0][1]"] * 2 + v["v[1][0]"]),
]
# name, declarations, extra parameters, expression, all names
UNIFORMS = [
    ("parameter", "", "uniform float4 v[2][2]", "a+v[1][0]", F4),
    ("global", "uniform float4 v[2][3];\n", "float4 b", "a+v[1][2]", F6),
    ("unqualified global", "float4 v[2][2];\n", "float4 b", "a+v[0][1]", F4),
    ("float", "", "uniform float v[2][3]", "a+v[1][2]", F6),
    ("samplers", "uniform sampler2D v[2][2];\n", "float4 b", "a+tex2D(v[1][0],a.xy)", F4),
    ("variable", "uniform float4 v[2][2];\n", "float4 b", "a+v[1][1-1]", F4),
    ("default argument", "uniform float4 v[2][3];\nfloat4 h(float4 q=v[1][0]){return q;}\n", "float4 b", "a+h()", F6),
    ("prototype default", "uniform float4 v[2][3];\nfloat4 h(float4 q=v[1][0]);\nfloat4 h(float4 q=v[1][0]){return q;}\n",
     "float4 b", "a+h()", F6),
    ("in a helper", "uniform float4 v[2][2];\nfloat4 h(int i){return v[1][i];}\n", "float4 b", "a+h(0)", F4),
]
REFUSED = [
    ("inner bound", "", "float4 v[2][2]", "return a+v[0][2];", "array index out of bounds"),
    ("outer bound", "", "float4 v[2][2]", "return a+v[2][0];", "array index out of bounds"),
    ("uniform bound", "", "uniform float4 v[2][2]", "return a+v[0][2];", "array index out of bounds"),
    ("input sum", "", "float4 v[2][2]", "return a+v[0][1+1];",
     "array index out of bounds"),
    ("input negative", "", "float4 v[2][2]", "return a+v[1][-1];",
     "array index out of bounds"),
    ("input outer sum", "", "float4 v[2][2]", "return a+v[1+1][0];",
     "array index out of bounds"),
    ("input variable", "", "float4 v[2][2]", "int j=2;return a+v[0][j];",
     "array index out of bounds"),
    ("input step", "", "float4 v[2][2]", "int j=2;return a+v[0][j++];",
     "array index out of bounds"),
    ("input float variable", "", "float4 v[2][2]", "float f=2;return a+v[0][f];",
     "array index out of bounds"),
    ("input loop", "", "float4 v[2][2]", "float4 r=a;for(int j=0;j<3;j++)r+=v[0][j];return r;",
     "array index out of bounds"),
    ("uniform sum", "", "uniform float4 v[2][2]", "return a+v[0][1+1];",
     "array index out of bounds"),
    ("uniform negative", "", "uniform float4 v[2][2]", "return a+v[1][-1];",
     "array index out of bounds"),
    ("uniform outer sum", "", "uniform float4 v[2][2]", "return a+v[1+1][0];",
     "array index out of bounds"),
    ("uniform variable", "", "uniform float4 v[2][2]", "int j=2;return a+v[0][j];",
     "array index out of bounds"),
    ("uniform step", "", "uniform float4 v[2][2]", "int j=2;return a+v[0][j++];",
     "array index out of bounds"),
    ("uniform float variable", "", "uniform float4 v[2][2]", "float f=2;return a+v[0][f];",
     "array index out of bounds"),
    ("uniform loop", "", "uniform float4 v[2][2]", "float4 r=a;for(int j=0;j<3;j++)r+=v[0][j];return r;",
     "array index out of bounds"),
    ("helper", "uniform float4 v[2][2];\nfloat4 h(int i){return v[0][i];}\n", "float4 b", "return h(2);",
     "array index out of bounds"),
    ("row", "float4 h(float4 q[2]){return q[0];}\n", "float4 v[2][2]", "return h(v[1]);", "nested-array-row"),
    ("whole", "float4 h(float4 q[2][2]){return q[1][0];}\n", "float4 v[2][2]", "return h(v);", "nested-array-row"),
    ("member", "struct S{float4 v[2][2];};\n", "S s", "return a+s.v[1][0];", "nested-array-member"),
]


def run_checks(compiler, work):
    failures, programs = [], 0

    def compile_one(stage, before, parameters, body):
        nonlocal programs
        programs += 1
        src, output = work / "s.cg", work / "s.bin"
        src.write_text("%sfloat4 main(float4 a:TEXCOORD0,%s):%s{%s}\n"
                       % (before, parameters, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
        output.unlink(missing_ok=True)
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        return run.returncode, output.read_bytes() if output.exists() else None, run.stdout + run.stderr

    for stage, base, first in (("fp", TEX, 1), ("vp", ATTR, 0)):
        for name, before, parameters, body, names, used, value in INPUTS:
            code, blob, text = compile_one(stage, before, parameters, body)
            if code or not blob:
                failures.append("%s input %s: refused: %s" % (stage, name, text.strip()[-300:]))
                continue
            slots = {n: first + k for k, n in enumerate(sorted(used))}
            table = {n: r for n, r in records(blob).items() if n.startswith("v")}
            if table != {n: base + slots[n] if n in slots else NONE for n in names}:
                failures.append("%s input %s: table %s" % (stage, name, table))
            if stage == "fp":
                actual = execute_fp(blob, [], inputs={"TEX%d" % i: slot_value(i) for i in range(10)})
                a = slot_value(0)
            else:
                actual, _ = evaluate_bindings(blob, {}, {"IN%d" % i: slot_value(i) for i in range(16)})
                a = slot_value(8)
            wanted = [value(a[l], {n: slot_value(s)[l] for n, s in slots.items()}) for l in range(4)]
            if list(actual) != wanted:
                failures.append("%s input %s: value %s, expected %s" % (stage, name, list(actual), wanted))
        for name, before, parameters, expression, names in UNIFORMS:
            code, blob, text = compile_one(stage, before, parameters, "return %s;" % expression)
            if code or not blob:
                failures.append("%s uniform %s: refused: %s" % (stage, name, text.strip()[-300:]))
                continue
            # The same program with a plain array: same code, other names.
            flat = lambda t: re.sub(r"v\[(\w+)\]\[([^\]]+)\]", lambda m: "v[%s]" % (
                int(m[1]) * (len(names) // 2) + int(m[2]) if m[2].isdigit() else "%d+%s" % (int(m[1]) * 2, m[2])), t)
            declare = lambda t: re.sub(r"v\[2\]\[(\d)\]", lambda m: "v[%d]" % (2 * int(m[1])), t)
            before_flat = "".join(declare(l) if l.startswith(("uniform", "float4 v")) else flat(l)
                                  for l in before.splitlines(True))
            code, twin, text = compile_one(stage, before_flat, declare(parameters), "return %s;" % flat(expression))
            if code or not twin:
                failures.append("%s uniform %s: plain array refused: %s" % (stage, name, text.strip()[-300:]))
                continue
            table = [(n, r) for n, r in records(blob).items() if n.startswith("v")]
            other = [r for n, r in records(twin).items() if n.startswith("v")]
            if [n for n, _ in table] != names or [r for _, r in table] != other:
                failures.append("%s uniform %s: table %s, plain array %s" % (stage, name, table, other))
            if not code_of(blob) or code_of(blob) != code_of(twin):
                failures.append("%s uniform %s: code differs from the plain array" % (stage, name))
        for name, before, parameters, body, wanted in REFUSED:
            code, blob, text = compile_one(stage, before, parameters, body)
            if code != 1 or blob is not None or wanted not in text:
                failures.append("%s refusal %s: exit code %d: %s" % (stage, name, code, text.strip()[-200:]))
    # Run-time indices into a uniform, by value for every element.
    grid = {"v[%d][%d]" % (i, j): [10.0 * i + j + 1 + l / 4 for l in range(4)] for i in range(2) for j in range(3)}
    for name, expression in (("both", "v[(int)b.x][(int)b.y]"), ("row", "v[(int)b.x][1]"), ("column", "v[1][(int)b.y]")):
        code, blob, text = compile_one("vp", "uniform float4 v[2][3];\n", "float4 b", "return a+%s;" % expression)
        if code or not blob or [n for n in records(blob) if n.startswith("v")] != list(grid):
            failures.append("vp run-time index %s: %s" % (name, text.strip()[-300:]))
            continue
        for i in range(2):
            for j in range(3):
                actual = evaluate(blob, grid, {0: [i, j, 0.0, 0.0], 8: [100.0] * 4}, indexed_constants=True)[0]
                wanted = grid["v[%d][%d]" % (1 if name == "column" else i, 1 if name == "row" else j)]
                if list(actual) != [100.0 + x for x in wanted]:
                    failures.append("vp run-time index %s at %d, %d: %s" % (name, i, j, actual))
    for failure in failures:
        print("FAIL " + failure)
    print("nested-array: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


def code_of(blob):
    """The microcode: word 6 is its size, word 7 its offset."""
    head = struct.unpack_from(">8I", blob)
    return blob[head[7]:head[7] + head[6]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        return run_checks(args.compiler, Path(directory))


if __name__ == "__main__":
    raise SystemExit(main())
