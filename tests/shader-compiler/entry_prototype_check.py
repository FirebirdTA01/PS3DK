"""A prototype of the entry function (entry-prototype).

`float4 main(float4 a : TEXCOORD0) : COLOR;` before or after the definition
was refused as a second definition of the entry point.  Measured on the
established compiler, in both stages:

* the parameters, their names and their semantics are the definition's; a
  semantic on a prototype's parameter is ignored with warning C7007, for any
  function;
* the semantic of the RESULT is the first declaration's.  A first prototype
  without one refuses the program (C5029), and the definition's is not read;
* only the definition's default value of a uniform counts;
* another `main` with other parameter types is refused, prototype or not
  (C5019), as are two definitions.

One difference is deliberate.  When a definition gives a parameter a default
value and its body uses that parameter, the established compiler refuses every
later prototype (C1106), even an identical one; with an unused parameter it
accepts it.  Here such a program compiles, with the definition's default.

An accepted program must produce the same container as its twin without the
prototype.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

RESULT = {"fp": "COLOR", "vp": "POSITION"}
A = "float4 main(float4 a:TEXCOORD0)"
B = "{return a;}"
PLAIN = A + ":%s" + B
OUT = "void main(float4 a:TEXCOORD0,out float4 o:%s)"
IN = "struct I{float4 p:TEXCOORD0;};\n"
RECORD = "struct O{float4 c:%s;};\n"
U = "float4 main(float4 a:TEXCOORD0,uniform float4 u%s)"
D = "=float4(1,2,3,4)"
SUM = "{return a+u;}"
BODY = "{O o;o.c=a;return o;}"

# name, source, twin without the prototype, whether C7007 is expected
ACCEPTED = [
    ("before", A + ":%s;\n" + PLAIN, PLAIN, True),
    ("after", PLAIN + "\n" + A + ":%s;", PLAIN, True),
    ("after_without_result", PLAIN + "\n" + A + ";", PLAIN, True),
    ("other_input", A + ":%s;\nfloat4 main(float4 a:TEXCOORD1):%s" + B,
     "float4 main(float4 a:TEXCOORD1):%s" + B, True),
    ("other_name", "float4 main(float4 q:TEXCOORD0):%s;\n" + PLAIN, PLAIN, True),
    ("result_from_prototype", "float4 main(float4 a):%s;\n" + A + B, PLAIN, False),
    ("result_not_from_definition", A + ":%s;\n" + A + ":TEXCOORD3" + B, PLAIN, True),
    ("repeated", A + ":%s;\n" + A + ";\n" + A + B, PLAIN, True),
    ("output_parameter", OUT + ";\n" + OUT + "{o=a*2;}", OUT + "{o=a*2;}", True),
    ("struct_result", RECORD + "O main(float4 a:TEXCOORD0);\nO main(float4 a:TEXCOORD0)" + BODY,
     RECORD + "O main(float4 a:TEXCOORD0)" + BODY, True),
    ("struct_input", IN + "float4 main(I i):%s;\nfloat4 main(I i):%s{return i.p;}",
     IN + "float4 main(I i):%s{return i.p;}", False),
    ("helper", "float4 h(float4 a:TEXCOORD5);\nfloat4 h(float4 a){return a;}\n" + A + ":%s{return h(a);}",
     "float4 h(float4 a){return a;}\n" + A + ":%s{return h(a);}", True),
    ("unused_helper", "float4 h(float4 a:TEXCOORD5);\n" + PLAIN, PLAIN, True),
    ("default_repeated", U % D + ":%s;\n" + U % D + ":%s" + SUM, U % D + ":%s" + SUM, True),
    ("default_only_on_prototype", U % D + ":%s;\n" + U % "" + ":%s" + SUM, U % "" + ":%s" + SUM, True),
    ("default_only_on_later_prototype", U % "" + ":%s" + SUM + U % D + ":%s;", U % "" + ":%s" + SUM, True),
    ("default_on_definition", U % "" + ":%s;\n" + U % D + ":%s" + SUM, U % D + ":%s" + SUM, True),
    ("default_then_prototype", U % D + ":%s" + SUM + U % D + ":%s;", U % D + ":%s" + SUM, True),
    ("default_then_plain_prototype", U % D + ":%s" + SUM + U % "" + ":%s;", U % D + ":%s" + SUM, True),
    ("control", PLAIN, PLAIN, False),
]

# name, source, text of the message
REFUSED = [
    ("result_missing_first", A + ";\n" + PLAIN, "C5029"),
    ("result_missing_first_of_two", A + ";\n" + A + ":%s;\n" + PLAIN, "C5029"),
    ("other_types", "float4 main(float2 a);\n" + PLAIN, "C5019"),
    ("other_types_defined", "float4 main(float2 a){return a.xyxy;}\n" + PLAIN, "C5019"),
    ("other_count", "void main(float4 a);\n" + OUT + "{o=a;}", "C5019"),
    ("two_definitions", PLAIN + "\n" + PLAIN, "multiple definitions of entry point"),
    ("other_result", "half4 main(float4 a:TEXCOORD0):%s;\n" + PLAIN, "C1107"),
    ("other_qualifier", "float4 main(out float4 a:TEXCOORD0):%s;\n" + PLAIN, "C1106"),
    ("never_defined", A + ":%s;", "entry point 'main' not found"),
]


def compile_one(compiler, work, stage, source):
    src, output = work / "s.cg", work / "s.bin"
    src.write_text(source.replace("%s", RESULT[stage]) + "\n", encoding="utf-8")
    output.unlink(missing_ok=True)
    run = subprocess.run([compiler, "-p", "sce_" + stage + "_rsx", "--emit-container", str(output), str(src)],
                         capture_output=True, text=True, timeout=30)
    return run.returncode, output.read_bytes() if output.exists() else b"", run.stdout + run.stderr


def run_checks(compiler, work):
    passed, failures = 0, []
    for stage in RESULT:
        for name, source, twin, warns in ACCEPTED:
            rc, blob, log = compile_one(compiler, work, stage, source)
            twin_rc, expected, _ = compile_one(compiler, work, stage, twin)
            if twin_rc != 0 or not expected:
                why = "the twin does not compile"
            elif rc != 0 or not blob:
                why = "refused: " + log.strip()[-300:]
            elif blob != expected:
                why = "differs from the twin without the prototype"
            elif ("C7007" in log) != warns:
                why = "C7007 expected: %s; got: %s" % (warns, log.strip()[-300:])
            else:
                passed += 1
                continue
            failures.append("%s %s: %s" % (stage, name, why))
        for name, source, message in REFUSED:
            rc, blob, log = compile_one(compiler, work, stage, source)
            if rc == 1 and not blob and message in log:
                passed += 1
            else:
                failures.append("%s %s: expected %r, rc=%d: %s" % (stage, name, message, rc, log.strip()[-300:]))
    for failure in failures:
        print("FAIL " + failure)
    total = 2 * (len(ACCEPTED) + len(REFUSED))
    print("entry-prototype: %d/%d passed" % (passed, total))
    return 0 if passed == total else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as directory:
        return run_checks(args.compiler, Path(directory))


if __name__ == "__main__":
    raise SystemExit(main())
