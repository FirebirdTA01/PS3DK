"""Defaults of uniform array parameters of main (array-default-records).

Measured on the established compiler, in both stages: every element of
`uniform float4 q[2] = {...}` has a default of its own in the parameter table,
read or not, as an array at file scope has; a matrix element has one for each
row.  Fragment programs hold the same values in their code.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp
from nested_array_initializer_check import defaults

A = [1.0, 2.0, 3.0, 4.0]
V4 = {"q[0]": [1, 2, 3, 4], "q[1]": [5, 6, 7, 8]}
LIST = "{{1,2,3,4},{5,6,7,8}}"
# name, parameters, expression, defaults, value
ACCEPTED = [
    ("vectors", "uniform float4 q[2]=" + LIST, "a+q[1]", V4, [6, 8, 10, 12]),
    ("first element", "uniform float4 q[2]=" + LIST, "a+q[0]", V4, [2, 4, 6, 8]),
    ("both elements", "uniform float4 q[2]=" + LIST, "q[0]*10+q[1]", V4, [15, 26, 37, 48]),
    ("flat list", "uniform float4 q[2]={1,2,3,4,5,6,7,8}", "a+q[1]", V4, [6, 8, 10, 12]),
    ("constructors", "uniform float4 q[2]={float4(1,2,3,4),float4(5,6,7,8)}", "a+q[1]", V4, [6, 8, 10, 12]),
    ("scalars", "uniform float q[3]={1,2,3}", "a+q[1]", {"q[0]": [1], "q[1]": [2], "q[2]": [3]}, [3, 4, 5, 6]),
    ("one element", "uniform float q[1]={7}", "a+q[0]", {"q[0]": [7]}, [8, 9, 10, 11]),
    ("float2", "uniform float2 q[2]={{1,2},{3,4}}", "float4(q[0],q[1])", {"q[0]": [1, 2], "q[1]": [3, 4]}, A),
    ("float3", "uniform float3 q[2]={{1,2,3},{4,5,6}}", "a+q[1].x", {"q[0]": [1, 2, 3], "q[1]": [4, 5, 6]},
     [5, 6, 7, 8]),
    ("half2", "uniform half2 q[2]={{1,2},{3,4}}", "a+q[0].x", {"q[0]": [1, 2], "q[1]": [3, 4]}, [2, 3, 4, 5]),
    ("no element read", "uniform float4 q[2]=" + LIST, "a", V4, A),
    ("expressions", "uniform float q[2]={1+1,-3*2}", "a+q[0]", {"q[0]": [2], "q[1]": [-6]}, [3, 4, 5, 6]),
    ("array of arrays", "uniform float q[2][2]={{1,2},{3,4}}", "a+q[1][0]",
     {"q[0][0]": [1], "q[0][1]": [2], "q[1][0]": [3], "q[1][1]": [4]}, [4, 5, 6, 7]),
    ("registers", "uniform float4 q[2]:C10=" + LIST, "a+q[1]", V4, [6, 8, 10, 12]),
    ("parameter after it", "uniform float4 q[2]=%s,uniform float4 z={9,8,7,6}" % LIST, "a+q[1]+z",
     dict(V4, z=[9, 8, 7, 6]), [15, 16, 17, 18]),
    ("parameter before it", "uniform float4 z={9,8,7,6},uniform float4 q[2]=" + LIST, "a+q[0]+z",
     dict(V4, z=[9, 8, 7, 6]), [11, 12, 13, 14]),
    # Two entries for each name in the table; only the value is checked.
    ("global array of the same name", "uniform float4 q[2]=" + LIST, "a+q[1]+h()", None, [27, 30, 33, 36]),
]
MATRICES = ("uniform float2x2 q[2]={{{1,2},{3,4}},{{5,6},{7,8}}}", "a+q[1][0].x",
            {"q[0][0]": [1, 2], "q[0][1]": [3, 4], "q[1][0]": [5, 6], "q[1][1]": [7, 8]}, [6, 7, 8, 9])
REFUSED = [
    ("one value", "uniform float4 q[2]=1", "a+q[1]"),
    ("too few", "uniform float q[3]={1,2}", "a+q[1]"),
    ("too many", "uniform float q[2]={1,2,3}", "a+q[1]"),
    ("samplers", "uniform sampler2D q[2]={1,2}", "a+tex2D(q[1],a.xy)"),
    ("run-time value", "uniform float q[2]={1,b}", "a+q[1]"),
    ("not uniform", "float4 q[2]=" + LIST, "a+q[1]"),
]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"
        for stage in ("fp", "vp"):
            rows = ACCEPTED + ([("matrices",) + MATRICES] if stage == "vp" else [])
            for row in rows + REFUSED:
                name, parameters, expression = row[:3]
                programs += 1
                before = "uniform float4 q[2]={{11,12,13,14},{21,22,23,24}};float4 h(){return q[1];}" \
                    if "same name" in name else ""
                src.write_text("%s\nfloat4 main(float4 a:TEXCOORD0,%s):%s{return %s;}\n"
                               % (before, parameters, "COLOR" if stage == "fp" else "POSITION", expression),
                               encoding="utf-8")
                output.unlink(missing_ok=True)
                run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                      str(src)], capture_output=True, text=True, timeout=30)
                text = (run.stdout + run.stderr).strip()[-300:]
                if len(row) == 3:
                    if run.returncode != 1 or output.exists():
                        failures.append("%s refusal %s: exit code %d: %s" % (stage, name, run.returncode, text))
                    continue
                if run.returncode or not output.exists():
                    failures.append("%s %s: refused: %s" % (stage, name, text))
                    continue
                blob, wanted, value = output.read_bytes(), row[3], [float(x) for x in row[4]]
                table = {n: list(v) for n, v in defaults(blob).items() if n[0] in "qz"}
                full = {n: [float(x) for x in v] + [0.0] * (4 - len(v)) for n, v in (wanted or {}).items()}
                if wanted is not None and table != full:
                    failures.append("%s %s: defaults %s, expected %s" % (stage, name, table, full))
                if stage == "fp":
                    actual = fp_eval.evaluate(blob, {"TEX0": A})
                else:
                    # Without a value from outside: it runs with the defaults.
                    actual = vp.evaluate(blob, {}, inputs={8: A}, binary32=True).get(0)
                if list(actual) != value:
                    failures.append("%s %s: value %s, expected %s" % (stage, name, list(actual), value))
    for failure in failures:
        print("FAIL " + failure)
    print("entry-array-default: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
