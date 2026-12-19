"""`&&`, `||` and `!` on a condition the compiler knows.

A switch written as a macro comes out as a condition that is partly fixed:

    #define SLOT(i) ((i) < SLOTS && count > (i) + 0.5)

With SLOTS a number, `(i) < SLOTS` is known when the program is compiled.
`false && x` is false and `true || x` is true, so the code behind a slot that
is switched off goes; `true && x` and `false || x` are `x`.

Each row is a source and its TWIN, the same program with the condition worked
out by hand.  The two must compile to the same bytes, and both are judged by
value on the same inputs.

Cg runs both operands of `&&` and `||`.  Measured on the established compiler:
a helper behind a constant-false `&&` still writes its out parameter, with the
texture read that needs, and still discards.  The rows at the end hold that:
only the VALUE of the condition is replaced.
"""
import argparse
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fp_eval
import fp_sources

HEAD = ("%sfloat4 main(float2 c : TEXCOORD0, float4 q : TEXCOORD1, uniform sampler2D s) : COLOR\n"
        "{\n float4 r = q;\n%s\n return r;\n}\n")
X = "{ r = r * tex2D(s, c) + tex2D(s, c * 2.0); }"
RUN = "q.x > 0.5"
SIDE = "float side(float2 c, sampler2D s, out float o) { o = tex2D(s, c).r; return o; }\n"
KILL = "float cut(float x) { if (x < 0.25) discard; return x; }\n"

# name, declarations, body, twin body
ROWS = [
    ("false_and_x", "", " if (3 < 0 && %s) %s" % (RUN, X), ""),
    ("x_and_false", "", " if (%s && 3 < 0) %s" % (RUN, X), ""),
    ("true_and_x", "", " if (3 < 7 && %s) %s" % (RUN, X), " if (%s) %s" % (RUN, X)),
    ("x_and_true", "", " if (%s && 3 < 7) %s" % (RUN, X), " if (%s) %s" % (RUN, X)),
    ("false_or_x", "", " if (3 < 0 || %s) %s" % (RUN, X), " if (%s) %s" % (RUN, X)),
    ("x_or_false", "", " if (%s || 3 < 0) %s" % (RUN, X), " if (%s) %s" % (RUN, X)),
    ("true_or_x", "", " if (3 < 7 || %s) %s" % (RUN, X), " " + X),
    ("x_or_true", "", " if (%s || 3 < 7) %s" % (RUN, X), " " + X),
    ("not_of_a_known", "", " if (!(3 < 0) && %s) %s" % (RUN, X), " if (%s) %s" % (RUN, X)),
    ("not_of_the_whole", "", " if (!(3 < 7 || %s)) %s" % (RUN, X), ""),
    ("ternary_false", "", " r = (3 < 0 && %s) ? tex2D(s, c) : r;" % RUN, ""),
    ("ternary_true", "", " r = (3 < 7 || %s) ? tex2D(s, c) : r;" % RUN, " r = tex2D(s, c);"),
    ("nested_to_two_tests", "", " if ((3 < 0 || %s) && (3 < 7 && q.y > 0.5)) %s" % (RUN, X),
     " if (%s && q.y > 0.5) %s" % (RUN, X)),
    ("nested_to_one_test", "", " if (3 < 7 && (3 < 0 || (2 > 1 && %s))) %s" % (RUN, X),
     " if (%s) %s" % (RUN, X)),
    ("nested_to_false", "", " if (%s || (q.y > 0.5 && (3 < 0 && q.z > 0.5))) %s" % (RUN, X),
     " if (%s || (q.y > 0.5 && false)) %s" % (RUN, X)),
    ("static_const_bool", "static const bool ON = false;\n", " if (ON && %s) %s" % (RUN, X), ""),
    ("slot_macro", "#define SLOTS 2\n#define SLOT(i) ((i) < SLOTS && q.x > (i) + 0.5)\n",
     " if (SLOT(0)) %s\n if (SLOT(3)) { r = r + tex2D(s, c * 3.0); }" % X,
     " if (q.x > (0) + 0.5) %s" % X),
    ("in_a_loop_body", "",
     " for (int i = 0; i < 3; i++) { if (i < 2 && %s) { r = r + tex2D(s, c * float(i + 1)); } }" % RUN,
     " for (int i = 0; i < 2; i++) { if (%s) { r = r + tex2D(s, c * float(i + 1)); } }" % RUN),
    # The same value on both sides, many times over: the proof that it is 0
    # or 1 is made once for each value, not once for each use (40 lines were
    # 2^40 steps).
    ("shared_operands", "", " bool b = q.x > 0.5;" + " b = b && b;" * 40 + " if (false || b) %s" % X,
     " bool b = q.x > 0.5;" + " b = b && b;" * 40 + " if (b) %s" % X),
    ("in_a_discard", "", " if (3 < 7 && q.z < 0.25) discard;", " if (q.z < 0.25) discard;"),
    # A discard under a condition that folds to false is no discard.
    ("discard_that_never_fires", "", " if (3 < 0 && q.y < 0.25) discard;", ""),
    ("discard_in_a_block_never_reached", "", " if (3 < 0 && q.y < 0.25) { r.x = 0.0; if (q.z < 0.25) discard; }", ""),
    # The operand behind the known one has an effect of its own: it stays.
    ("out_write_behind_false_and", SIDE,
     " float o = 0.0;\n if (3 < 0 && side(c, s, o) > 0.5) { r.x = 1.0; }\n r.y = o;",
     " float o = 0.0;\n side(c, s, o);\n r.y = o;"),
    ("discard_behind_false_and", KILL,
     " if (3 < 0 && cut(q.y) > 0.5) { r.x = 1.0; }", " cut(q.y);"),
    ("discard_behind_true_or", KILL,
     " if (3 < 7 || cut(q.y) > 0.5) { r.x = 1.0; }", " cut(q.y);\n r.x = 1.0;"),
]
# Rows where the twin is the same program but not written the same way by the
# later steps; they are judged by value only.
VALUE_ONLY = {"in_a_loop_body"}
# name -> (texture reads, KIL instructions) the program must still have.
KEPT = {"out_write_behind_false_and": (1, 0), "discard_behind_false_and": (0, 1),
        "discard_behind_true_or": (0, 1), "false_and_x": (0, 0), "x_and_false": (0, 0),
        "ternary_false": (0, 0), "static_const_bool": (0, 0), "not_of_the_whole": (0, 0),
        "true_and_x": (2, 0), "slot_macro": (2, 0),
        "discard_that_never_fires": (0, 0), "discard_in_a_block_never_reached": (0, 0), "in_a_discard": (0, 1)}

INPUTS = [{"TEX0": [0.25, 0.75, 0.0, 1.0], "TEX1": [x, y, z, 1.0]}
          for x in (0.125, 0.75) for y in (0.125, 0.75) for z in (0.125, 0.75)]
TEX, KIL = {0x17, 0x18, 0x19, 0x2F, 0x31}, 0x12


# Whole programs with their outcome for one TEXCOORD0: True = drawn.
# - A value that only has the type bool is not replaced for `false || x` or
#   `true && x`: the helper hands a raw number on, and the operator's own
#   result is what the program had before (for `false ||` a negative number
#   becomes 0, so the bool converted to float is not negative).  The missing
#   conversion at the helper's return is a separate fault with its own test.
# - Constants are compared in their common type: 16777217 is 16777216 as a
#   float, so `==` holds and `>` does not.
MAIN = "float4 main(float4 q : TEXCOORD0) : COLOR { %s return q; }\n"
RAW = "bool4 helper(float4 q) { return q; }\n"
EXACT = [
    ("raw_number_behind_false_or", RAW + MAIN % "if (float(false || helper(q).x) < 0) discard;",
     [-0.25, 0.0, 0.25, 1.0], True),
    ("whole_number_equals_float", MAIN % "if ((16777217 == 16777216.0) && q.z > 0) discard;",
     [0.5, 0.0, 0.25, 1.0], False),
    ("whole_number_equals_float_other_side", MAIN % "if ((16777217 == 16777216.0) && q.z > 0) discard;",
     [0.5, 0.0, -0.25, 1.0], True),
    ("whole_number_not_above_float", MAIN % "if ((16777217 > 16777216.0) && q.z > 0) discard;",
     [0.5, 0.0, 0.25, 1.0], True),
]


def texture(unit, s, t):
    """Stands for every texture: a different value at each point."""
    return [0.5 + 0.25 * s, 0.25 + 0.5 * t, 0.125 + s * t, 0.75]


def compile_text(compiler, work, name, text):
    src, out = os.path.join(work, name + ".cg"), os.path.join(work, name + ".fpo")
    with open(src, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)
    try:
        p = subprocess.run([compiler, "-p", "sce_fp_rsx", "--emit-container", out, src],
                           capture_output=True, text=True, timeout=30)
    except subprocess.TimeoutExpired:
        return None, ["the compiler did not finish in 30 s"]
    if p.returncode != 0 or not os.path.exists(out):
        return None, (p.stdout + p.stderr).strip().splitlines()[-1:]
    with open(out, "rb") as f:
        return f.read(), []


def counts(blob):
    ops = [w[0] >> 24 & 63 for w, _ in fp_sources.instructions(fp_sources.ucode_words(blob))]
    return sum(o in TEX for o in ops), sum(o == KIL for o in ops), len(ops)


def values(blob):
    out = []
    for inputs in INPUTS:
        # zero_temps: a part of a register that nothing wrote reads as 0 (the
        # compiler leaves such a load of 0 out; measured on the PS3).
        got = fp_eval.evaluate(blob, inputs, texture=texture, scalar_kill=True, zero_temps=True)
        out.append(None if got is None else list(got))
    return out


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler")
    args = parser.parse_args()
    failures, discarded, drawn = [], 0, 0
    with tempfile.TemporaryDirectory(prefix="fp-fold-constant-logic-") as work:
        for name, decl, body, twin in ROWS:
            a, why_a = compile_text(args.compiler, work, name, HEAD % (decl, body))
            b, why_b = compile_text(args.compiler, work, name + "-twin", HEAD % (decl, twin))
            if a is None or b is None:
                failures.append("%s: refused: %s" % (name, why_a or why_b))
                continue
            reads, kils, length = counts(a)
            if name not in VALUE_ONLY and a != b:
                failures.append("%s: %d reads and %d instructions, the twin has %d and %d"
                                % (name, reads, length, counts(b)[0], counts(b)[2]))
            if name in KEPT and (reads, kils) != KEPT[name]:
                failures.append("%s: %d reads and %d KIL, want %d and %d"
                                % ((name, reads, kils) + KEPT[name]))
            try:
                va, vb = values(a), values(b)
            except (fp_eval.Unmodelled, fp_eval.UndefinedValue) as exc:
                failures.append("%s: evaluator: %s" % (name, exc))
                continue
            if va != vb:
                failures.append("%s: values differ from the twin's" % name)
            if name.startswith("discard_behind") or name == "in_a_discard":  # rows that can discard
                discarded += sum(v is None for v in va)
                drawn += sum(v is not None for v in va)
            print("%-28s reads %d, KIL %d, instructions %d" % (name, reads, kils, length))
        for name, text, tex0, want_drawn in EXACT:
            blob, why = compile_text(args.compiler, work, name, text)
            if blob is None:
                failures.append("%s: refused: %s" % (name, why))
                continue
            try:
                got = fp_eval.evaluate(blob, {"TEX0": tex0}, scalar_kill=True, zero_temps=True)
            except (fp_eval.Unmodelled, fp_eval.UndefinedValue) as exc:
                failures.append("%s: evaluator: %s" % (name, exc))
                continue
            if (got is not None) != want_drawn:
                failures.append("%s: %s, want %s" % (name, "drawn" if got is not None else "discarded",
                                                     "drawn" if want_drawn else "discarded"))
            print("%-28s %s" % (name, "drawn" if got is not None else "discarded"))
    # The discard rows must show both outcomes, or they prove nothing.
    if not failures and (discarded == 0 or drawn == 0):
        failures.append("the discard rows give %d discarded and %d drawn fragments; both must occur"
                        % (discarded, drawn))
    for line in failures:
        print("FAIL:", line)
    print("fp-fold-constant-logic: %s" % ("PASS" if not failures else "FAIL (%d)" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
