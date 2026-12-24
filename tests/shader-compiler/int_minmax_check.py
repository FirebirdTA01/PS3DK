#!/usr/bin/env python3
"""min and max of ints are floats, so min(5, 7) / 2 is 2.5.  clamp stays an int.

Measured on the established compiler, in both stages.

usage: int_minmax_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval  # noqa: E402
from vp_pow_vector_check import evaluate as evaluate_vp  # noqa: E402

A = [5.0, 7.0, 1.0, 0.0]
# (statements that set r, r); i5 and i7 are ints with the values 5 and 7
VALUES = (
    ("r = min(5, 7) / 2;", 2.5),
    ("r = max(5, 7) / 2;", 3.5),
    ("r = min(i5, i7) / 2;", 2.5),
    ("r = max(i5, i7) / 2;", 3.5),
    ("r = min(int3(5, 7, 9), 6).z / 4;", 1.5),
    ("r = min(int2(i5, i7), int2(9, 9)).y / 2;", 3.5),
    ("r = -min(5, 7) / 2;", -2.5),
    ("r = (min(5, 7) / 2) * 2;", 5.0),
    ("r = clamp(min(5, 7), 0, 3) / 2;", 1.5),
    # an int again
    ("int k = min(5, 7) / 2; r = k;", 2.0),
    ("int k = min(i5, i7); r = k / 2;", 2.0),
    ("r = clamp(i5, 1, i7) / 2;", 2.0),
    ("r = i5 / 2;", 2.0),
    # an array index
    ("float t[4]; t[0] = 3; t[1] = 4; t[2] = 6; t[3] = 8; r = t[min(1, 2)];", 4.0),
    ("float t[4]; t[0] = 3; t[1] = 4; t[2] = 6; t[3] = 8; for (int i = 0; i < 4; i++) r += t[min(i, 2)];", 19.0),
    # the overload that a source function gets: 1 float, 2 int
    ("r = pick(min(i5, i7));", 1.0),
    ("r = pick(max(5, 7));", 1.0),
    ("r = pick(clamp(i5, 1, i7));", 2.0),
)
TOP = "float pick(float v) { return 1; }\nfloat pick(int v) { return 2; }\n"
BODY = "int i5 = (int)a.x; int i7 = (int)a.y; float r = 0; %s"
FORM = {
    "fp": "float4 main(float4 a : TEXCOORD0) : COLOR { " + BODY + " return float4(r, 0, 0, 0); }\n",
    "vp": "void main(float4 p : POSITION, float4 a : TEXCOORD0, out float4 op : POSITION, out float4 col : COLOR0)"
          " { " + BODY + " op = p; col = float4(r, 0, 0, 0); }\n",
}


def main():
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    bad = []
    with tempfile.TemporaryDirectory() as tmp:
        source, binary = Path(tmp) / "s.cg", Path(tmp) / "s.bin"
        for stage in ("fp", "vp"):
            for body, want in VALUES:
                source.write_text(TOP + FORM[stage] % body)
                binary.unlink(missing_ok=True)
                r = subprocess.run([sys.argv[1], "-p", "sce_%s_rsx" % stage, "--emit-container", str(binary), str(source)],
                                   capture_output=True, text=True, timeout=60)
                if r.returncode:
                    bad.append("%s %s: refused: %s" % (stage, body, r.stderr.strip()[:200]))
                    continue
                blob = binary.read_bytes()
                if stage == "fp":
                    got = fp_eval.evaluate(blob, {"TEX0": A}, zero_temps=True)[0]
                else:
                    got = evaluate_vp(blob, {}, inputs={0: [0, 0, 0, 1], 8: A}, binary32=True)[1][0]
                if not abs(got - want) <= 1e-3:
                    bad.append("%s %s: %s, expected %s" % (stage, body, got, want))
    for line in bad:
        print("FAIL", line)
    if not bad:
        print("int-minmax: PASS (%d programs in both stages)" % len(VALUES))
    return bool(bad)


if __name__ == "__main__":
    sys.exit(main())
