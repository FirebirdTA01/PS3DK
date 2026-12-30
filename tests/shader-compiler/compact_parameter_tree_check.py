"""The parameter list of compact CGB containers, and the runtime's lookup in it.

Measured on the established compiler: arrays and structs are trees of
(name, parent, resource); see tools/rsx-cg-compiler/src/compact_parameter_tree.h.
An expected list is written `p=8 a=- 1>0=1 1>1=0`: parameter p with resource 8,
parent a without one, and below entry 1 the elements 0 and 1.  A fragment
uniform has `u`: its resource is the list of the places it is patched in.

The established compiler leaves the name of a second index empty in vertex
programs; the rows marked with SECOND have the index instead.

When a parameter and a file-scope uniform of one name are both arrays or
matrices, it writes the elements of both below one entry, or leaves the second
one out; the rows marked with TWO have an entry for each.

Before this, uniform arrays were not listed in vertex programs, and other
arrays and structs were flat names, which PSGL does not find.
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

NONE = 0xFFFF
S = "struct S{float4 x,y;};"
VP = "float4 main(float4 p:TEXCOORD0,%s):POSITION{return %s;}"
FP = "float4 main(float4 p:TEXCOORD0,%s):COLOR{return %s;}"


def fetch(*elements):
    return "+".join("tex2Dlod(a[%s],p)" % e for e in elements)


# name, declarations, parameters, expression, expected
VERTEX = [
    ("samplers in order", "", "uniform sampler2D a[2]", fetch(0, 1), "p=8 a=0"),
    ("samplers reversed", "", "uniform sampler2D a[2]", fetch(1, 0), "p=8 a=- 1>0=1 1>1=0"),
    ("samplers, last unread", "", "uniform sampler2D a[2]", fetch(0), "p=8 a=- 1>0=0"),
    ("samplers, gap", "", "uniform sampler2D a[3]", fetch(0, 2), "p=8 a=- 1>0=0 1>2=1"),
    ("samplers, unit between", "", "uniform sampler2D a[2],uniform sampler2D b:TEXUNIT1",
     "tex2Dlod(b,p)+" + fetch(0, 1), "p=8 a=- 1>0=0 1>1=2 b=1"),
    ("samplers on one unit", "", "uniform sampler2D a[2]:TEXUNIT3", fetch(0, 1), "p=8 a=- 1>0=3 1>1=3"),
    ("samplers after another", "", "uniform sampler2D b,uniform sampler2D a[2]", "tex2Dlod(b,p)+" + fetch(0, 1),
     "p=8 b=0 a=1"),
    ("one sampler", "", "uniform sampler2D a[1]", fetch(0), "p=8 a=0"),
    ("unread samplers", "", "uniform sampler2D a[2],uniform sampler2D b:TEXUNIT2", "p", "p=8"),
    ("samplers, SECOND", "", "uniform sampler2D a[2][2]", fetch("0][0", "0][1", "1][0", "1][1"),
     "p=8 a=- 1>0=- 2>0=0 2>1=1 1>1=- 5>0=2 5>1=3"),
    ("uniforms", "", "uniform float4 a[2]", "p+a[0]+a[1]", "p=8 a=- 1>0=467 1>1=466"),
    ("uniforms, p unread", "", "uniform float4 a[2]", "a[0]+a[1]", "a=- 0>0=467 0>1=466"),
    ("uniforms, one read", "", "uniform float4 a[3]", "p+a[1]", "p=8 a=- 1>1=467"),
    ("uniforms, two digits", "", "uniform float4 a[12]", "p+a[11]+a[10]", "p=8 a=- 1>10=467 1>11=466"),
    ("uniforms, run-time index", "", "uniform float4 a[3]", "a[(int)p.x]", "p=8 a=465"),
    ("uniforms on registers", "", "uniform float4 a[2]:C10", "a[0]+a[1]", "a=10"),
    ("uniforms on registers, one read", "", "uniform float4 a[2]:C10", "p+a[1]", "p=8 a=- 1>1=11"),
    ("global uniforms", "uniform float4 a[2];", "float4 q", "q+a[1]", "q=0 a=- 1>1=467"),
    ("uniforms between", "", "uniform float4 c,uniform float4 a[2],uniform float4 d", "c+a[0]+d+p",
     "p=8 c=467 a=- 2>0=466 d=465"),
    ("uniforms, SECOND", "", "uniform float4 a[2][2]", "p+a[1][0]", "p=8 a=- 1>1=- 2>0=467"),
    ("unread on a register", "", "uniform float4 a:C5,uniform float4 b", "p+b", "p=8 b=467"),
    ("matrix", "", "uniform float4x4 a", "mul(a,p)", "p=8 a=256"),
    ("matrix row", "", "uniform float4x4 a", "p+a[1]", "p=8 a=256"),
    ("matrices", "", "uniform float4x4 m,uniform float4x4 a[2]", "mul(m,p)+mul(a[0],p)+mul(a[1],p)",
     "p=8 m=256 a=260"),
    ("matrices, one read", "", "uniform float4x4 a[2]", "mul(a[1],p)", "p=8 a=- 1>1=256"),
    ("struct", S, "uniform S a", "a.y+a.x", "a=- 0>x=467 0>y=466"),
    ("struct, one read", S, "uniform S a", "p+a.y", "p=8 a=- 1>y=467"),
    ("struct in a struct", S + "struct T{float4 k;S s;};", "uniform T a", "a.s.y+a.k",
     "a=- 0>k=467 0>s=- 2>y=466"),
    ("struct with a matrix", "struct S{float4x4 m;float4 y;};", "uniform S a", "mul(a.m,p)+a.y",
     "p=8 a=- 1>m=256 1>y=467"),
    ("member and parameter of one name", S, "uniform S a,uniform float4 x", "p+a.x+x", "p=8 a=- 1>x=467 x=466"),
    ("inputs", "", "float4 a[2]", "p+a[1]+a[0]", "p=8 a=0"),
    ("inputs, one read", "", "float4 a[2]", "p+a[1]", "p=8 a=- 1>1=0"),
    ("inputs with a semantic", "", "float4 a[2]:TEXCOORD1,float4 b:TEXCOORD5", "p+a[0]+a[1]", "p=8 a=9"),
    # A parameter and a file-scope uniform of one name are two entries.
    ("input and global", "uniform float4 a;float4 h(){return a;}", "float4 a:TEXCOORD1", "a+h()", "a=9 a=467"),
    ("input and global array", "uniform float4 a[2];float4 h(){return a[0]+a[1];}", "float4 a:TEXCOORD1", "a+h()",
     "a=9 a=- 1>0=467 1>1=466"),
    ("array and global", "uniform float4 a;float4 h(){return a;}", "uniform float4 a[2]", "a[0]+h()",
     "a=- 0>0=467 a=466"),
    ("arrays of one name, TWO", "uniform float4 a[2]:C20;float4 h(){return a[1];}", "uniform float4 a[2]:C10",
     "a[0]+a[1]+h()", "a=10 a=- 1>1=21"),
    ("matrix and global array, TWO", "uniform float4 a[2];float4 h(){return a[0];}", "uniform float4x4 a", "mul(a,p)+h()",
     "p=8 a=256 a=- 2>0=467"),
    ("input struct", S, "S a", "p+a.x+a.y", "p=8 a=- 1>x=0 1>y=1"),
    ("input array in a struct", "struct S{float4 x[2];};", "S a", "p+a.x[1]+a.x[0]", "p=8 a=- 1>x=0"),
    ("input array in a struct, one read", "struct S{float4 x[2];};", "S a", "p+a.x[1]", "p=8 a=- 1>x=- 2>1=0"),
]
FRAGMENT = [
    ("samplers", "", "uniform sampler2D a[2]", fetch(0, 1), "a=- 0>0=0 0>1=1"),
    ("samplers, one read", "", "uniform sampler2D a[2]", fetch(1), "a=- 0>1=0"),
    ("unread", "", "uniform sampler2D a[2],uniform sampler2D b:TEXUNIT2,uniform float4 c", "p", ""),
    ("samplers, two indices", "", "uniform sampler2D a[2][2]", fetch("1][0", "0][1"), "a=- 0>0=- 1>1=1 0>1=- 3>0=0"),
    ("uniforms", "", "uniform float4 a[2]", "a[0]+a[1]", "a=- 0>0=u 0>1=u"),
    ("uniforms, one read", "", "uniform float4 a[3]", "p+a[0]", "a=- 0>0=u"),
    ("three indices", "", "uniform float4 a[2][2][2]", "p+a[1][0][1]", "a=- 0>1=- 1>0=- 2>1=u"),
    ("matrix", "", "uniform float4x4 a", "mul(a,p)", "a=- 0>0=u 0>1=u 0>2=u 0>3=u"),
    ("matrix row", "", "uniform float4x4 a", "p+a[1]", "a=- 0>1=u"),
    ("struct", S, "uniform S a,uniform float4 x", "p+a.x+x", "a=- 0>x=u x=u"),
    ("struct with a sampler", "struct S{float4 x;sampler2D t;};", "uniform S a", "a.x+tex2Dlod(a.t,p)",
     "a=- 0>x=u 0>t=0"),
    ("array and global", "uniform float4 a;float4 h(){return a;}", "uniform float4 a[2]", "a[0]+h()",
     "a=- 0>0=u a=u"),
    ("parameter and global", "uniform float4 a;float4 h(){return a;}", "uniform float4 a", "a+h()*p", "a=u a=u"),
    ("matrix and global array, TWO", "uniform float4 a[2];float4 h(){return a[0];}", "uniform float4x4 a", "a[1]+h()",
     "a=- 0>1=u a=- 2>0=u"),
    ("scalar, one unread", "", "uniform float4 a,uniform float4 b", "p+b", "b=u"),
]


def entries(blob):
    """[(name, parent, resource)], with "u" for a listed fragment uniform."""
    at = 0x20 + struct.unpack_from(">H", blob, 8)[0]
    at += struct.unpack_from(">H", blob, at)[0]
    size, count, places = struct.unpack_from(">3H", blob, at)
    table = struct.unpack_from(">%dH" % places, blob, at + 6 + 8 * count)
    strings = blob[at + 6 + 8 * count + 2 * places:at + size]
    result, patched = [], set()
    for i in range(count):
        name, parent, resource = struct.unpack_from(">IHH", blob, at + 6 + 8 * i)
        if resource != NONE and resource >= 0x400:
            first = resource - 0x400 + 2
            offsets = table[first:first + table[first - 1]]
            assert offsets, "a listed uniform is patched nowhere"
            assert not patched & set(offsets), "two uniforms are patched in one place"
            patched |= set(offsets)
            resource = "u"
        result.append((strings[name:strings.index(b"\0", name)].decode(), parent, resource))
    return result


def write(tree):
    return " ".join("%s%s=%s" % ("" if parent == NONE else "%d>" % parent, name, "-" if resource == NONE else resource)
                    for name, parent, resource in tree)


def full_name(tree, index):
    name, parent, _ = tree[index]
    if parent == NONE:
        return name
    return full_name(tree, parent) + ("[%s]" % name if name.isdigit() else "." + name)


def run_checks(compiler, lister, work):
    failures, programs = [], 0
    for stage, template, rows in (("vp", VP, VERTEX), ("fp", FP, FRAGMENT)):
        for name, declarations, parameters, expression, expected in rows:
            programs += 1
            src, output = work / "s.cg", work / "s.cgb"
            src.write_text(declarations + "\n" + template % (parameters, expression) + "\n", encoding="utf-8")
            output.unlink(missing_ok=True)
            run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-cgb-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            if run.returncode or not output.exists():
                failures.append("%s %s: refused: %s" % (stage, name, (run.stdout + run.stderr).strip()[-300:]))
                continue
            tree = entries(output.read_bytes())
            if write(tree) != expected:
                failures.append("%s %s: %s, expected %s" % (stage, name, write(tree), expected))
                continue
            # The runtime: each entry has its full name, and is found by it.
            # PSGL has no parameter for a parent, and `a` finds the first `a[..`.
            missing = ["a[7]", "a.q", "a]", "a[0", "0", "y", "a.0", ""]
            names = [full_name(tree, i) for i in range(len(tree))]
            leaves = [n for n, (_, _, resource) in zip(names, tree) if resource != NONE]
            root = "a" if "a" in leaves else next((n for n in leaves if n.startswith("a[")), "-")
            run = subprocess.run([lister, str(output)] + missing + ["a"], capture_output=True, text=True, timeout=30)
            wanted = []
            for i in range(len(tree)):
                path = full_name(tree, i)
                first = [full_name(tree, k) for k in range(len(tree))].index(path)
                wanted.append((i, path, len(path) + 1, path[:4], first))
            actual, psgl = [], []
            for line in run.stdout.splitlines():
                if line.startswith("P "):
                    psgl.append(line[2:])
                    continue
                if line.startswith("? "):
                    asked, index, found = line[2:].split("|")
                    if (asked == "a" and found != root) or \
                            (asked != "a" and (int(index) < len(tree) or found != "-")):
                        failures.append("%s %s: a lookup finds the wrong entry: %s" % (stage, name, line))
                    continue
                f = line.split(" ")
                actual.append((int(f[0]), f[1], int(f[2]), f[4], int(f[5])))
            if psgl != leaves:
                failures.append("%s %s: PSGL has %s, expected %s" % (stage, name, psgl, leaves))
            if run.returncode or actual != wanted:
                failures.append("%s %s: runtime exit code %d: %s, expected %s"
                                % (stage, name, run.returncode, actual, wanted))
    # A parent that does not come first is refused, not followed for ever.
    blob = bytearray(output.read_bytes())
    at = 0x20 + struct.unpack_from(">H", blob, 8)[0]
    at += struct.unpack_from(">H", blob, at)[0]
    struct.pack_into(">H", blob, at + 6 + 4, 0)
    output.write_bytes(blob)
    if subprocess.run([lister, str(output)], capture_output=True, timeout=30).returncode != 3:
        failures.append("a program with an entry that is its own parent was read")
    for failure in failures:
        print("FAIL " + failure)
    print("compact-parameter-tree: %d programs, %d failures" % (programs, len(failures)))
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    parser.add_argument("lister", help="cgb_map_names.c with the runtime's cgb_parse.c")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        return run_checks(args.compiler, args.lister, Path(directory))


if __name__ == "__main__":
    raise SystemExit(main())
