"""Which uniform array a read belongs to, and which of its elements.

Measured on the established compiler, in both stages:

- a parameter of main and a file-scope array can have one name; each marks
  only its own elements as used, and only those get a register;
- a file-scope array that the program has written to in part keeps the values
  of the uniform in its other elements when it is passed to a function.
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

A = [1.0, 2.0, 3.0, 4.0]
LIST = "={{1,2,3,4},{5,6,7,8}}"
OTHER = "uniform float4 q[2]={{11,12,13,14},{21,22,23,24}};"
U = "uniform float4 u[2]" + LIST + ";"
U3 = ("uniform float4 u[3]={{1,2,3,4},{5,6,7,8},{9,10,11,12}};float4 h(float4 p[3]){return p[0]+p[1]*2+p[2]*3;}"
      "void w(float4 a){u[0]=a*10;}float4 g(){return h(u);}")
H = U + "float4 h(float4 p[2]){return p[0]+p[1]*2;}"
NO = -1
# name, file scope, parameter, body, value, and for each record of q in the
# table: its register in a vertex program, or NO if it is not used.
SAME_NAME = [
    ("one element each", OTHER + "float4 h(){return q[0];}", "uniform float4 q[2]" + LIST, "return a+q[1]+h();",
     [17, 20, 23, 26], [NO, 467, 466, NO]),
    ("both of the parameter", OTHER + "float4 h(){return q[1];}", "uniform float4 q[2]" + LIST,
     "return a+q[1]+q[0]+h();", [28, 32, 36, 40], [467, 466, NO, 465]),
    ("parameter not read", OTHER + "float4 h(){return q[0];}", "uniform float4 q[2]" + LIST, "return a+h();",
     [12, 14, 16, 18], [NO, NO, 467, NO]),
    ("file scope not read", OTHER, "uniform float4 q[2]" + LIST, "return a+q[1];", [6, 8, 10, 12], [NO, 467, NO, NO]),
    ("different sizes", "uniform float4 q[3]={{11,12,13,14},{21,22,23,24},{31,32,33,34}};float4 h(){return q[2];}",
     "uniform float4 q[2]" + LIST, "return a+q[0]+h();", [33, 36, 39, 42], [467, NO, NO, NO, 466]),
    ("parameter passed on", OTHER + "float4 h(){return q[0];}float4 k(float4 p[2]){return p[1];}",
     "uniform float4 q[2]" + LIST, "return a+k(q)+h();", [17, 20, 23, 26], [NO, 467, 466, NO]),
]
# A run-time index uses the whole array, of its own declaration only.
RUN_TIME = [
    ("run-time index of the parameter", OTHER + "float4 h(){return q[0];}", "uniform float4 q[2]" + LIST,
     "return q[(int)a.w-3]+h();", [16, 18, 20, 22], [466, 467, 465, NO]),
    ("run-time index at file scope", OTHER + "float4 h(int i){return q[i];}", "uniform float4 q[2]" + LIST,
     "return a+q[1]+h((int)a.w-3);", [27, 30, 33, 36], [NO, 467, 465, 466]),
]
# While a local or a parameter of main hides the file-scope array.
HIDDEN = [
    ("taken", "", "{float4 u=a;if(a.x<2)w(a);}return h(u);", [47, 62, 77, 92]),
    ("not taken", "", "{float4 u=a;if(a.x>2)w(a);}return h(u);", [38, 44, 50, 56]),
    ("read in the block", "", "float4 r;{float4 u=a;if(a.x<2)w(a);r=g();}return r;", [47, 62, 77, 92]),
    ("local array", "", "{float4 u[2]={a,a};if(a.x<2)w(a);}return h(u);", [47, 62, 77, 92]),
    ("written before", "", "{float4 u=a;w(a*0);if(a.x<2)w(a);}return h(u);", [47, 62, 77, 92]),
    ("write after it", "", "{float4 u=a;if(a.x<2)w(a);}u[1]=a;return u[1];", [1, 2, 3, 4]),
    ("last element, not taken", "", "{float4 u=a;if(a.x>2)w(a);}u[2]=a;return u[2];", [1, 2, 3, 4]),
    ("write after it, passed on", "", "{float4 u=a;if(a.x<2)w(a);}u[1]=a;return h(u);", [39, 54, 69, 84]),
    ("parameter, taken", ",uniform float4 u", "if(a.x<2)w(a);return g();", [47, 62, 77, 92]),
    ("parameter, not taken", ",uniform float4 u", "if(a.x>2)w(a);return g();", [38, 44, 50, 56]),
]
WRITTEN = [
    ("first", H, "u[0]=a*10;return h(u);", [20, 32, 44, 56]),
    ("second", H, "u[1]=a*10;return h(u);", [21, 42, 63, 84]),
    ("both", H, "u[0]=a*10;u[1]=a;return h(u);", [12, 24, 36, 48]),
    ("one component", H, "u[0].y=a.w*10;return h(u);", [11, 52, 17, 20]),
    ("sum", H, "u[1]+=a;return h(u);", [13, 18, 23, 28]),
    ("run-time if, not taken", H, "if(a.x>2)u[0]=a*10;return h(u);", [11, 14, 17, 20]),
    ("run-time if, taken", H, "if(a.x<2)u[0]=a*10;return h(u);", [20, 32, 44, 56]),
    ("between two calls", H, "u[0]=a*10;float4 r=h(u);u[1]=a;return r+h(u);", [32, 56, 80, 104]),
    ("by a function", U + "void w(float4 a){u[1]=a*10;}float4 h(float4 p[2]){return p[0]+p[1]*2;}",
     "w(a);return h(u);", [21, 42, 63, 84]),
    ("passed on twice", H + "float4 f(float4 z[2]){return h(z);}", "u[0]=a*10;return f(u);", [20, 32, 44, 56]),
    ("parameter of the same name", U + "float4 h(float4 u[2]){return u[0]+u[1]*2;}", "u[0]=a*10;return h(u);",
     [20, 32, 44, 56]),
    ("parameter written to", U + "float4 h(float4 p[2]){p[1]+=1;return p[0]+p[1]*2;}", "u[0]=a*10;return h(u)+u[1];",
     [27, 40, 53, 66]),
    ("scalars", "uniform float u[3]={1,2,3};float h(float p[3]){return p[0]+p[1]*10+p[2]*100;}",
     "u[1]=a.w;return float4(h(u),1,2,3);", [341, 1, 2, 3]),
    ("copy", H, "u[0]=a*10;float4 r[2]=u;return r[0]+r[1]*2;", [20, 32, 44, 56]),
    ("copy after a run-time if", H, "if(a.x<2)u[0]=a*10;float4 r[2]=u;return r[0]+r[1]*2;", [20, 32, 44, 56]),
    ("in one arm of two", H, "if(a.x>2)u[1]=a;else u[0]=a*10;return h(u);", [20, 32, 44, 56]),
    ("local array of the name", H, "float4 u[3];if(a.x<2)u[0]=a*10;u[1]=a;u[2]=a;float4 r[3]=u;return r[0]+r[1]+r[2];",
     [12, 24, 36, 48]),
    ("copy to an array", H, "float4 r[2]={a,a};u[0]=a*10;r=u;return r[0]+r[1]*2;", [20, 32, 44, 56]),
]


def records(blob):
    """(register or NO, used) of every record named q[..], in table order."""
    count, first = struct.unpack_from(">2I", blob, 12)
    found = []
    for at in range(first, first + 48 * count, 48):
        name = struct.unpack_from(">I", blob, at + 16)[0]
        if name and blob[name:blob.index(b"\0", name)].startswith(b"q["):
            found.append((struct.unpack_from(">i", blob, at + 12)[0], struct.unpack_from(">I", blob, at + 40)[0]))
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    failures, programs = [], 0
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.bin"
        for stage in ("fp", "vp"):
            rows = [(n, g, "," + p, b, v, r) for n, g, p, b, v, r in SAME_NAME + (RUN_TIME if stage == "vp" else [])]
            rows += [("written " + n, g, "", b, v, None) for n, g, b, v in WRITTEN]
            rows += [("hidden, " + n, U3, p, b, v, None) for n, p, b, v in HIDDEN]
            for name, before, parameter, body, value, registers in rows:
                programs += 1
                src.write_text("%s\nfloat4 main(float4 a:TEXCOORD0%s):%s{%s}\n"
                               % (before, parameter, "COLOR" if stage == "fp" else "POSITION", body), encoding="utf-8")
                output.unlink(missing_ok=True)
                run = subprocess.run([args.compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output),
                                      str(src)], capture_output=True, text=True, timeout=30)
                if run.returncode or not output.exists():
                    failures.append("%s %s: refused: %s" % (stage, name, (run.stdout + run.stderr).strip()[-300:]))
                    continue
                blob = output.read_bytes()
                if stage == "fp":
                    actual = fp_eval.evaluate(blob, {"TEX0": A})
                else:
                    # Without a value from outside: it runs with the defaults.
                    actual = vp.evaluate(blob, {}, inputs={8: A}, binary32=True, predication=True,
                                         indexed_constants=True).get(0)
                if list(actual) != [float(x) for x in value]:
                    failures.append("%s %s: value %s, expected %s" % (stage, name, list(actual), value))
                if registers is None:
                    continue
                table = records(blob)
                if stage == "fp":
                    table = [used for _, used in table]
                    wanted = [int(r != NO) for r in registers]
                else:
                    wanted = [(r, int(r != NO)) for r in registers]
                if table != wanted:
                    failures.append("%s %s: records %s, expected %s" % (stage, name, table, wanted))
    for failure in failures:
        print("FAIL " + failure)
    print("uniform-array-identity: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
