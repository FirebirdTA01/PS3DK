"""Uniform arrays of int, unsigned int and bool.

Measured on the established compiler, in both stages: they have the registers,
the record type and the defaults of a float array of the same shape; a default
is converted to the element type (1.7 is 1 for int, 2 is 1 for bool).
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp
from nested_array_initializer_check import defaults
from pow_constant_check import patch_uniform
from uniform_array_identity_check import NO, records

A = [1.0, 2.0, 3.0, 4.0]
FLOAT = 1045      # float; float2 to float4 follow it
SCALARS = "return float4(q[1],q[0],q[2],1);"
ALL = [467, 466, 465]
D = "int q[3]={1,2,3}"
# name, declaration of q (tried at file scope and as a parameter), body, value,
# defaults of the elements, their registers in a vertex program
BOTH = [
    ("int", D, SCALARS, [2, 1, 3, 1], [[1], [2], [3]], ALL),
    ("unsigned int", "unsigned " + D, SCALARS, [2, 1, 3, 1], [[1], [2], [3]], ALL),
    ("bool", "bool q[3]={true,false,true}", SCALARS, [0, 1, 1, 1], [[1], [0], [1]], ALL),
    ("int from fractions", "int q[3]={1.7,-2.5,3}", SCALARS, [-2, 1, 3, 1], [[1], [-2], [3]], ALL),
    ("bool from numbers", "bool q[3]={2,0,-1}", SCALARS, [0, 1, 1, 1], [[1], [0], [1]], ALL),
    ("int2", "int2 q[3]={{1,2},{3,4},{5,6}}", "return float4(q[1],q[0]);", [3, 4, 1, 2], [[1, 2], [3, 4], [5, 6]],
     [467, 466, NO]),
    ("int4", "int4 q[2]={{1,2,3,4},{5,6,7,8}}", "return float4(q[1])+q[0];", [6, 8, 10, 12],
     [[1, 2, 3, 4], [5, 6, 7, 8]], [467, 466]),
    ("bool4", "bool4 q[2]={{true,false,true,false},{true,true,true,true}}", "return float4(q[1])+q[0];", [2, 1, 2, 1],
     [[1, 0, 1, 0], [1, 1, 1, 1]], [467, 466]),
    ("division", D, "return float4(q[2]/2,q[2]/2.0,q[2]%2,1);", [1, 1.5, 1, 1], [[1], [2], [3]], [NO, NO, 467]),
    ("comparisons", D, "return float4(q[1]==2,q[0]<q[1],q[2]>5,1);", [1, 1, 0, 1], [[1], [2], [3]], ALL),
    ("if on bool", "bool q[2]={true,false}", "float4 r=a;if(q[0])r+=1;if(q[1])r+=10;return r;", [2, 3, 4, 5],
     [[1], [0]], [467, 466]),
    ("select on bool", "bool q[2]={true,false}", "return q[1]?a:a*2;", [2, 4, 6, 8], [[1], [0]], [NO, 467]),
    ("array of arrays", "int q[2][2]={{1,2},{3,4}}", "return a+q[1][0];", [4, 5, 6, 7], [[1], [2], [3], [4]],
     [NO, NO, 467, NO]),
    ("as an argument", D, "return h(q,a);", [5, 7, 9, 11], [[1], [2], [3]], [NO, 467, 466]),
    ("argument written to", D, "return w(q,a);", [10, 17, 24, 31], [[1], [2], [3]], [NO, NO, 467]),
    # Its value comes from outside: 5 in q[1].
    ("no default", "int q[3]", "return a+q[1];", [6, 7, 8, 9], [None] * 3, [NO, 467, NO]),
]
RUN_TIME = [("run-time index", D, "return a+q[(int)a.w-3];", [3, 4, 5, 6], [[1], [2], [3]], [465, 466, 467])]
HELPERS = ("float4 h(int p[3],float4 a){return a*p[1]+p[2];}"
           "float4 w(int p[3],float4 a){p[1]=7;return a*p[1]+p[2];}")


def types(blob):
    count, first = struct.unpack_from(">2I", blob, 12)
    return {struct.unpack_from(">I", blob, at)[0] for at in range(first, first + 48 * count, 48)
            if blob[struct.unpack_from(">I", blob, at + 16)[0]:].startswith(b"q[")}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"
        for stage in ("fp", "vp"):
            for place in ("file scope", "parameter"):
                for name, declaration, body, value, wanted, registers in BOTH + (RUN_TIME if stage == "vp" else []):
                    programs += 1
                    title = "%s %s, %s" % (stage, name, place)
                    outside = place == "file scope"
                    src.write_text("%s%s\nfloat4 main(float4 a:TEXCOORD0%s):%s{%s}\n" % (
                        HELPERS, "uniform %s;" % declaration if outside else "",
                        "" if outside else ",uniform " + declaration,
                        "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
                    output.unlink(missing_ok=True)
                    run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                          str(src)], capture_output=True, text=True, timeout=30)
                    if run.returncode or not output.exists():
                        failures.append("%s: refused: %s" % (title, (run.stdout + run.stderr).strip()[-300:]))
                        continue
                    blob = output.read_bytes()
                    given = {} if wanted[0] else {"q[1]": [5.0, 0.0, 0.0, 0.0]}
                    if stage == "fp":
                        filled = blob
                        for uniform, values in given.items():
                            filled = patch_uniform(filled, uniform, values)
                        actual = fp_eval.evaluate(filled, {"TEX0": A})
                    else:
                        actual = vp.evaluate(blob, given, inputs={8: A}, binary32=True, predication=True,
                                             indexed_constants=True).get(0)
                    if list(actual) != [float(x) for x in value]:
                        failures.append("%s: value %s, expected %s" % (title, list(actual), value))
                    if types(blob) != {FLOAT + len(wanted[0] or [0]) - 1}:
                        failures.append("%s: record types %s" % (title, types(blob)))
                    table = [list(v) for n, v in defaults(blob).items() if n.startswith("q[")]
                    full = [[float(x) for x in v] + [0.0] * (4 - len(v)) for v in wanted if v]
                    if table != full:
                        failures.append("%s: defaults %s, expected %s" % (title, table, full))
                    found = records(blob)
                    expected = [(r, int(r != NO)) for r in registers]
                    if stage == "fp":
                        found, expected = [used for _, used in found], [used for _, used in expected]
                    if found != expected:
                        failures.append("%s: records %s, expected %s" % (title, found, expected))
    for failure in failures:
        print("FAIL " + failure)
    print("integer-uniform-array: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
