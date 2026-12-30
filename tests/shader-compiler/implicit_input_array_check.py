"""Input arrays of the entry function without a semantic (implicit-input-array).

Measured on the established compiler, in both stages: every element is an
input of its own.  Elements that are read take the lowest free slot each
(TEXCOORD in fragment programs, ATTR in vertex programs) in declaration order,
together with the other inputs without a semantic; an element nothing reads
has none.  An array WITH a semantic keeps one slot per element, read or not.

Before this, a vertex array took one slot for the next input to start from and
a fragment array with a semantic reserved only its first, so two inputs could
share one slot and the program read a wrong value.

Each row lists the slot of every input, None for no slot.  The program is run
with a different value in every slot, and the parameter table is compared.
"""
import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

from rect_matrix_check import execute_fp
from vp_binding_check import evaluate_bindings

NONE, TEX, ATTR = 3256, 3220, 2113
S = "struct S{float4 v[2];float4 w;};\n"
T = "struct S{float4 v[2]:TEXCOORD1;float4 w;};\n"

# name, declarations before main, parameters after `float4 a : TEXCOORD0`,
# result, {input: (fragment, vertex) slot}
ROWS = [
    ("second only", "", "float4 v[2]", "a+v[1]", {"v[0]": None, "v[1]": (1, 0)}),
    ("first only", "", "float4 v[2]", "a+v[0]", {"v[0]": (1, 0), "v[1]": None}),
    ("both", "", "in float4 v[2]", "a+v[0]*2+v[1]", {"v[0]": (1, 0), "v[1]": (2, 1)}),
    ("none", "", "float4 v[2]", "a", {"v[0]": None, "v[1]": None}),
    ("const", "", "const float4 v[2],float4 b", "a+v[1]*2+b", {"v[0]": None, "v[1]": (1, 0), "b": (2, 1)}),
    ("then vector", "", "float4 v[2],float4 b", "a+v[0]+v[1]*2+b*4", {"v[0]": (1, 0), "v[1]": (2, 1), "b": (3, 2)}),
    ("after vector", "", "float4 b,float4 v[2]", "a+v[1]*2+b", {"b": (1, 0), "v[0]": None, "v[1]": (2, 1)}),
    ("after unread", "", "float4 b,float4 v[2]", "a+v[1]", {"b": None, "v[0]": None, "v[1]": (1, 0)}),
    ("ends", "", "float4 v[3],float4 b", "a+v[0]+v[2]*2+b*4", {"v[0]": (1, 0), "v[1]": None, "v[2]": (2, 1), "b": (3, 2)}),
    ("two arrays", "", "float4 v[2],float4 u[2]", "a+v[1]*2+u[0]", {"v[0]": None, "v[1]": (1, 0), "u[0]": (2, 1), "u[1]": None}),
    ("one element", "", "float4 v[1],float4 b", "a+v[0]*2+b", {"v[0]": (1, 0), "b": (2, 1)}),
    ("half", "", "half4 v[2],float4 b", "a+v[1]*2+b", {"v[0]": None, "v[1]": (1, 0), "b": (2, 1)}),
    ("gap", "", "float4 k:TEXCOORD1,float4 v[3],float4 b", "a+k+v[0]*2+v[2]*4+b*8",
     {"k": (1, 9), "v[0]": (2, 0), "v[1]": None, "v[2]": (3, 1), "b": (4, 2)}),
    ("dead", "", "float4 v[2],float4 b", "a+b+(false?v[0]:a)", {"v[0]": None, "v[1]": None, "b": (1, 0)}),
    ("helper", "float4 h(float4 q[2]){return q[1];}\n", "float4 v[2],float4 b", "a+h(v)*2+b",
     {"v[0]": None, "v[1]": (1, 0), "b": (2, 1)}),
    ("semantic then vector", "", "float4 v[2]:TEXCOORD1,float4 b", "a+v[1]*2+b",
     {"v[0]": (1, 9), "v[1]": (2, 10), "b": (3, 0)}),
    ("unread semantic then vector", "", "float4 v[2]:TEXCOORD1,float4 b", "a+b",
     {"v[0]": (1, 9), "v[1]": (2, 10), "b": (3, 0)}),
    ("unread colour tail", "", "float4 x[2]:COLOR1,float4 v[4]", "a+v[0]+v[1]*2+v[2]*4+v[3]*8",
     {"v[0]": (1, 0), "v[1]": (2, 1), "v[2]": (3, 2), "v[3]": (4, 3)}),
    ("member", S, "S s,float4 b", "a+s.v[1]*2+s.w+b*4", {"s.v[0]": None, "s.v[1]": (1, 0), "s.w": (2, 1), "b": (3, 2)}),
    ("two structs", S, "S s,S t", "a+s.v[1]+t.v[0]*2+t.w*4",
     {"s.v[0]": None, "s.v[1]": (1, 0), "s.w": None, "t.v[0]": (2, 1), "t.v[1]": None, "t.w": (3, 2)}),
    ("member with semantic", T, "S s,float4 b", "a+s.v[1]*2+s.w+b*4",
     {"s.v[0]": (1, 9), "s.v[1]": (2, 10), "s.w": (3, 0), "b": (4, 1)}),
    ("matrix first", "", "float3x3 m,float4 v[2]", "a+v[1]*2+float4(m[2],1)", {"m[2]": (3, 2), "v[0]": None, "v[1]": (4, 3)}),
    ("matrix last", "", "float4 v[2],float3x3 m,float4 b", "a+v[1]*2+float4(m[2],1)+b",
     {"v[0]": None, "v[1]": (1, 0), "m[2]": (4, 3), "b": (5, 4)}),
]

# Vertex programs: name, declarations, parameters, body, slots, value of
# output k from the values in slots 0 and 1.
INOUT_ROWS = [
    ("inout then array", "", "inout float4 k:POSITION,float4 v[2]", "k=k+v[1]*2;", {"v[1]": 1}, lambda k, v: k + v * 2),
    ("inout written then array", "", "inout float4 k:POSITION,float4 v[2]", "k=v[1]*2;", {"v[1]": 1}, lambda k, v: v * 2),
    ("inout then vector", "", "inout float4 k:POSITION,float4 b", "k=k+b*2;", {"b": 1}, lambda k, v: k + v * 2),
    ("vector then inout", "", "float4 b,inout float4 k:POSITION", "k=k+b*2;", {"b": 1}, lambda k, v: k + v * 2),
    ("inout then member", "struct S{float4 w;};\n", "inout float4 k:POSITION,S s", "k=k+s.w*2;", {"s.w": 1},
     lambda k, v: k + v * 2),
]


def total(name, count):
    return "+".join("%s[%d]" % (name, i) for i in range(count))


# stage, name, declarations, parameters, result, compiles
W = "struct S{float4 w;};\n"
LIMIT_ROWS = [
    ("fp", "array after ten", "", "float4 v[10]:TEXCOORD0,float4 b[2]", "b[1]", False),
    ("fp", "vector after ten", "", "float4 v[10]:TEXCOORD0,float4 b", "b", False),
    ("fp", "vector after nine", "", "float4 v[9]:TEXCOORD0,float4 b", "b", True),
    ("fp", "member after ten", W, "float4 v[10]:TEXCOORD0,S s", "s.w", False),
    ("fp", "unread after ten", "", "float4 v[10]:TEXCOORD0,float4 b", "v[0]", True),
    ("fp", "ten elements", "", "float4 v[10]", total("v", 10), True),
    ("fp", "eleven elements", "", "float4 v[11]", total("v", 11), False),
    ("fp", "one of eleven", "", "float4 v[11]", "v[10]", True),
    ("fp", "explicit tail read", "", "float4 v[2]:TEXCOORD9", "v[1]", False),
    ("fp", "explicit tail unread", "", "float4 v[2]:TEXCOORD9", "v[0]", True),
    ("fp", "third colour", "", "float4 x:COLOR2", "x", False),
    ("fp", "third colour member", "struct S{float4 w:COLOR2;};\n", "S s", "s.w", False),
    ("fp", "last coordinate", "", "float4 x:TEXCOORD9", "x", True),
    ("vp", "third colour", "", "float4 x:COLOR2", "x", False),
    ("vp", "third colour member", "struct S{float4 w:COLOR2;};\n", "S s", "s.w", False),
    ("vp", "sixteen elements", "", "float4 v[16]", total("v", 16), True),
    ("vp", "seventeen elements", "", "float4 v[17]", total("v", 17), False),
    ("vp", "vector after sixteen", "", "float4 v[16]:ATTR0,float4 b", "b", False),
    ("vp", "vector after fifteen", "", "float4 v[15]:ATTR0,float4 b", "b", True),
    ("vp", "member after sixteen", W, "float4 v[16]:ATTR0,S s", "s.w", False),
    ("vp", "explicit tail read", "", "float4 v[2]:TEXCOORD7", "v[1]", False),
    ("vp", "explicit tail unread", "", "float4 v[2]:TEXCOORD7", "v[0]", True),
]

# An unread array that runs past the last slot: stage, semantic, resources of
# its two elements.  Both spellings, `x[k]` and `s.x[k]`, are checked.
# ATTR is not a fragment semantic (measured: the established compiler refuses
# it there), so the fp ATTR14 row is not here; entry-unknown-semantic-test
# covers ATTR in the fragment stage as a refusal.
TAIL_ROWS = [
    ("fp", "COLOR1", 2758, NONE), ("fp", "COLOR3", NONE, NONE), ("fp", "TEXCOORD9", TEX + 9, NONE),
    ("vp", "COLOR1", ATTR + 4, NONE), ("vp", "COLOR3", NONE, NONE),
    ("vp", "TEXCOORD7", ATTR + 15, NONE), ("vp", "TEXCOORD9", NONE, NONE), ("vp", "ATTR15", ATTR + 15, NONE),
]


def slot_value(slot):
    """Different in every slot and lane, exact in half precision."""
    return [slot * 4 + lane + 1.0 for lane in range(4)]


def expected(result, slots):
    """Evaluates the result expression lane by lane from the slot values."""
    lanes = []
    for lane in range(4):
        text = result.replace("h(v)", "v[1]").replace("(false?v[0]:a)", "a").replace("float4(m[2],1)", "m[2]")
        for name in sorted(slots, key=len, reverse=True):
            if name in text:
                value = 1.0 if name == "m[2]" and lane == 3 else slot_value(slots[name])[lane]
                text = text.replace(name, "(%r)" % value)
        lanes.append(float(eval(text, {"__builtins__": {}})))
    return lanes


def records(blob):
    head = struct.unpack_from(">8I", blob)
    found = {}
    for i in range(head[3]):
        entry = struct.unpack_from(">12I", blob, head[4] + 48 * i)
        found[blob[entry[4]:blob.index(b"\0", entry[4])].decode()] = entry[1]
    return found


def run_checks(compiler, work):
    failures = []
    for stage, column, base in (("fp", 0, TEX), ("vp", 1, ATTR)):
        for name, before, parameters, result, inputs in ROWS:
            src, output = work / "s.cg", work / "s.bin"
            src.write_text("%sfloat4 main(float4 a:TEXCOORD0,%s):%s{return %s;}\n"
                           % (before, parameters, "COLOR" if stage == "fp" else "POSITION", result), encoding="utf-8")
            output.unlink(missing_ok=True)
            run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            if run.returncode or not output.exists():
                failures.append("%s %s: refused: %s" % (stage, name, (run.stdout + run.stderr).strip()[-300:]))
                continue
            blob = output.read_bytes()
            slots = {key: value[column] for key, value in inputs.items() if value}
            slots["a"] = 0 if stage == "fp" else 8
            table = records(blob)
            for key in list(inputs) + ["a"]:
                want = base + slots[key] if key in slots else NONE
                if table.get(key) != want:
                    failures.append("%s %s: %s has resource %s, expected %s" % (stage, name, key, table.get(key), want))
            if stage == "fp":
                actual = execute_fp(blob, [], inputs={"TEX%d" % i: slot_value(i) for i in range(10)})
            else:
                actual, _ = evaluate_bindings(blob, {}, {"IN%d" % i: slot_value(i) for i in range(16)})
            if list(actual) != expected(result, slots):
                failures.append("%s %s: value %s, expected %s" % (stage, name, list(actual), expected(result, slots)))
    # An explicit inout input keeps its slot, also when only its output is used.
    for name, before, parameters, body, wanted, value in INOUT_ROWS:
        src, output = work / "i.cg", work / "i.bin"
        src.write_text("%svoid main(%s){%s}\n" % (before, parameters, body), encoding="utf-8")
        output.unlink(missing_ok=True)
        run = subprocess.run([compiler, "-p", "sce_vp_rsx", "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        if run.returncode or not output.exists():
            failures.append("vp %s: refused: %s" % (name, (run.stdout + run.stderr).strip()[-300:]))
            continue
        blob = output.read_bytes()
        table = records(blob)
        for key, slot in wanted.items():
            if table.get(key) != ATTR + slot:
                failures.append("vp %s: %s has resource %s" % (name, key, table.get(key)))
        actual, _ = evaluate_bindings(blob, {}, {"IN%d" % i: slot_value(i) for i in range(16)})
        if list(actual) != [value(slot_value(0)[lane], slot_value(1)[lane]) for lane in range(4)]:
            failures.append("vp %s: value %s" % (name, list(actual)))
    # A read input beyond the last slot is refused; an unread one is not.
    for stage, name, before, parameters, result, accepted in LIMIT_ROWS:
        src, output = work / "l.cg", work / "l.bin"
        src.write_text("%sfloat4 main(%s):%s{return %s;}\n"
                       % (before, parameters, "COLOR" if stage == "fp" else "POSITION", result), encoding="utf-8")
        output.unlink(missing_ok=True)
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        if (run.returncode, output.exists()) != ((0, True) if accepted else (1, False)):
            failures.append("%s %s: exit code %d, output %s" % (stage, name, run.returncode, output.exists()))
    for stage, semantic, first, second in TAIL_ROWS:
        for member in (False, True):
            src, output = work / "t.cg", work / "t.bin"
            src.write_text(("struct S{float4 x[2]:%s;};\nfloat4 main(S s,float4 v):%s{return v;}\n" if member else
                            "float4 main(float4 x[2]:%s,float4 v):%s{return v;}\n")
                           % (semantic, "COLOR" if stage == "fp" else "POSITION"), encoding="utf-8")
            output.unlink(missing_ok=True)
            run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            table = records(output.read_bytes()) if run.returncode == 0 and output.exists() else {}
            name = "s.x" if member else "x"
            got = [table.get(name + "[0]"), table.get(name + "[1]"), table.get("v")]
            if got != [first, second, TEX if stage == "fp" else ATTR]:
                failures.append("%s unread %s:%s: resources %s" % (stage, name, semantic, got))
    # Fragment OUTPUTS have four colours, unlike the inputs.
    for index in (2, 3):
        for name, text in (("main.c", "struct O{float4 c:COLOR%d;};\nO main(float4 a:TEXCOORD0){O o;o.c=a;return o;}\n"),
                           ("o.c", "struct O{float4 c:COLOR%d;};\nvoid main(float4 a:TEXCOORD0,out O o){o.c=a;}\n"),
                           ("c", "void main(float4 a:TEXCOORD0,out float4 c:COLOR%d){c=a;}\n")):
            src, output = work / "o.cg", work / "o.bin"
            src.write_text(text % index, encoding="utf-8")
            output.unlink(missing_ok=True)
            run = subprocess.run([compiler, "-p", "sce_fp_rsx", "--emit-container", str(output), str(src)],
                                 capture_output=True, text=True, timeout=30)
            got = records(output.read_bytes()).get(name) if run.returncode == 0 and output.exists() else None
            if got != 2757 + index:
                failures.append("fp output %s:COLOR%d has resource %s" % (name, index, got))
    # An array of matrices keeps a slot for every row (fragment only; vertex programs refuse it).
    src, output = work / "m.cg", work / "m.bin"
    src.write_text("float4 main(float4 a:TEXCOORD0,float2x2 m[2]:TEXCOORD1,float4 b):COLOR{return a+b;}\n", encoding="utf-8")
    run = subprocess.run([compiler, "-p", "sce_fp_rsx", "--emit-container", str(output), str(src)],
                         capture_output=True, text=True, timeout=30)
    if run.returncode or records(output.read_bytes()).get("b") != TEX + 5:
        failures.append("fp matrix array: b is not on TEXCOORD5")
    for failure in failures:
        print("FAIL " + failure)
    print("implicit-input-array: %d programs, %d failures" % (2 * len(ROWS) + len(INOUT_ROWS) + len(LIMIT_ROWS) + 2 * len(TAIL_ROWS) + 7, len(failures)))
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        return run_checks(args.compiler, Path(directory))


if __name__ == "__main__":
    raise SystemExit(main())
