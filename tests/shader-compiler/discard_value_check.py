"""Discard value check: evaluate FP containers with fp_eval and verify that
for each discard shape both outcomes (discarded and surviving) occur, and
that the surviving colour is correct.

Shapes covered:
  1. discard before an output write   (fp_discard_before_f, inline)
  2. discard after an output write    (inline)
  3. discard inside an if/else         (inline)
  4. six discards, one per operator    (fp_discard_ops_f.cg, from the corpus)
  5. two discards, different conditions (inline)
  6. a nested discard whose condition is its own, with a colour that also
     depends on the outer if            (inline)

Every input row is judged against the conditions the SOURCE states, not
against bytes: the expected discard/colour of each row is computed from the
source conditions of the shape, and a row whose conditions do not say
exactly what the row expects fails.  For the six-discard shape each input
makes exactly one of the six conditions true (or none, for the surviving
row), so a compiler that drops or inverts ONE discard cannot hide behind
the others.

Usage: discard_value_check.py <compiler> [shader-dir]
"""
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fp_eval import evaluate, Unmodelled


def compile_shader(compiler, source, profile="sce_fp_rsx"):
    """Compile a source string and return the container bytes."""
    with tempfile.TemporaryDirectory(prefix="discard-value-") as work:
        src = os.path.join(work, "shader.cg")
        dst = os.path.join(work, "shader.bin")
        with open(src, "w") as fh:
            fh.write(source)
        result = subprocess.run(
            [compiler, "-p", profile, "--emit-container", dst, src],
            capture_output=True, timeout=60)
        if result.returncode != 0:
            raise RuntimeError("compile failed: %s" % result.stderr.decode())
        with open(dst, "rb") as fh:
            return fh.read()


def check_shape(name, source, inputs):
    """Compile, evaluate and check one shape.

    inputs is a list of (input_dict, expected_discard, expected_colour).
    expected_discard: True means the fragment must be discarded (None result).
    expected_colour: the four floats the output must carry when it survives.
    Returns (pass_count, fail_count, failures)."""
    passes = 0
    fails = 0
    failures = []
    try:
        blob = compile_shader(COMPILER, source)
    except RuntimeError as e:
        failures.append("  %s: %s" % (name, e))
        return 0, 1, failures
    for inp, expected_discard, expected_colour in inputs:
        try:
            result = evaluate(blob, inp, scalar_kill=True)
        except Unmodelled as e:
            failures.append("  %s: Unmodelled for %s: %s" % (name, inp, e))
            fails += 1
            continue
        actually_discarded = result is None
        if actually_discarded != expected_discard:
            direction = "expected discard but got" if expected_discard else "expected survive but got"
            failures.append("  %s: %s %s for input %s" % (name, direction, result, inp))
            fails += 1
            continue
        if not expected_discard and expected_colour is not None:
            if len(result) != len(expected_colour):
                failures.append("  %s: colour length mismatch for input %s: got %s"
                               % (name, inp, result))
                fails += 1
                continue
            for i, (got, want) in enumerate(zip(result, expected_colour)):
                if got != want:
                    failures.append("  %s: colour lane %d mismatch for input %s: got %s, want %s"
                                    % (name, i, inp, got, want))
                    fails += 1
                    break
            else:
                passes += 1
        else:
            passes += 1
    return passes, fails, failures


# --- Shape 1: discard before an output write ---
# if (c.a < 0.5) discard; o = c;
# Discards when c.a < 0.5; survives with o = c when c.a >= 0.5.
SHAPE_BEFORE = """
void main(float4 c : TEXCOORD0, out float4 o : COLOR)
{
    if (c.a < 0.5) discard;
    o = c;
}
"""
# The surviving rows carry four distinct, non-zero, fx12-exact channels, so a
# swapped or lost channel cannot pass unnoticed.  c.a is the only lane that
# varies; the other three are fixed and distinct.
BEFORE_INPUTS = [
    ({'TEX0': [0.125, 0.25, 0.375, -0.75]}, True, None),
    ({'TEX0': [0.125, 0.25, 0.375, 0.0]}, True, None),
    ({'TEX0': [0.125, 0.25, 0.375, 0.25]}, True, None),
    ({'TEX0': [0.125, 0.25, 0.375, 0.5]}, False, [0.125, 0.25, 0.375, 0.5]),
    ({'TEX0': [0.125, 0.25, 0.375, 0.75]}, False, [0.125, 0.25, 0.375, 0.75]),
    ({'TEX0': [0.125, 0.25, 0.375, 1.0]}, False, [0.125, 0.25, 0.375, 1.0]),
]

# --- Shape 2: discard after an output write ---
# o = c; if (c.a < 0.5) discard;
# The output is written first, then the discard kills the fragment.
SHAPE_AFTER = """
void main(float4 c : TEXCOORD0, out float4 o : COLOR)
{
    o = c;
    if (c.a < 0.5) discard;
}
"""
AFTER_INPUTS = BEFORE_INPUTS  # Same conditions

# --- Shape 3: discard inside an if/else ---
# if (c.a > 0.5) { o = c; } else { discard; }
# Survives when c.a > 0.5; discards when c.a <= 0.5.
SHAPE_IFELSE = """
void main(float4 c : TEXCOORD0, out float4 o : COLOR)
{
    if (c.a > 0.5) {
        o = c;
    } else {
        discard;
    }
}
"""
IFELSE_INPUTS = [
    ({'TEX0': [0.125, 0.25, 0.375, -0.75]}, True, None),
    ({'TEX0': [0.125, 0.25, 0.375, 0.0]}, True, None),
    ({'TEX0': [0.125, 0.25, 0.375, 0.25]}, True, None),
    ({'TEX0': [0.125, 0.25, 0.375, 0.5]}, True, None),
    ({'TEX0': [0.125, 0.25, 0.375, 0.75]}, False, [0.125, 0.25, 0.375, 0.75]),
    ({'TEX0': [0.125, 0.25, 0.375, 1.0]}, False, [0.125, 0.25, 0.375, 1.0]),
]

# --- Shape 4: six discards, one per operator (fp_discard_ops_f.cg) ---
# The six source conditions, in source order:
#   c.x < d.x, c.y > d.y, c.z <= d.z, c.w >= d.w, c.x == d.y, c.y != d.z
# The shader writes o = c + d, so a surviving row's colour is c + d.
# Each DISCARD input below makes exactly ONE of the six conditions true, so
# dropping any single discard must fail its own input; the surviving input
# makes NONE true.  The test re-derives which conditions each input makes
# true and fails if it is not exactly the one the row expects.
SHAPE_OPS = None  # Loaded from the shader file
OPS_CONDITIONS = [
    ("c.x <  d.x", lambda c, d: c[0] < d[0]),
    ("c.y >  d.y", lambda c, d: c[1] > d[1]),
    ("c.z <= d.z", lambda c, d: c[2] <= d[2]),
    ("c.w >= d.w", lambda c, d: c[3] >= d[3]),
    ("c.x == d.y", lambda c, d: c[0] == d[1]),
    ("c.y != d.z", lambda c, d: c[1] != d[2]),
]
# (c, d, the one true condition or None).  The rows after the sixth are there for
# conditions with another operator, another component or an abs(): every such
# change of one condition that can change an outcome changes one of these.
OPS_PAIRS = [
    ((0.125, 0.25, 0.375, 0.5), (0.125, 0.25, 0.25, 0.625), None),
    ((0.125, 0.25, 0.375, 0.5), (0.25, 0.25, 0.25, 0.625), 0),
    ((0.125, 0.375, 0.5, 0.25), (0.125, 0.25, 0.375, 0.375), 1),
    ((0.125, 0.375, 0.25, 0.5), (0.125, 0.375, 0.375, 0.625), 2),
    ((0.125, 0.25, 0.375, 0.5), (0.125, 0.25, 0.25, 0.125), 3),
    ((0.25, 0.125, 0.375, 0.5), (0.125, 0.25, 0.125, 0.625), 4),
    ((0.125, 0.25, 0.375, 0.5), (0.125, 0.25, 0.125, 0.625), 5),
    ((0.375, 0.375, 0.5, 0.125), (0.375, 0.875, 0.375, 0.375), None),
    ((0.625, 0.125, 0.25, 0.125), (0.125, 0.125, 0.125, 0.375), None),
    ((0.75, 0.25, 0.75, 0.875), (0.75, 0.875, 0.25, 0.875), 3),     # c.w == d.w
    ((0.5, 0.375, 0.375, 0.625), (0.5, 0.375, 0.375, 0.75), 2),     # c.z == d.z
    ((0.625, 0.5, 0.875, 0.25), (0.375, 0.875, 0.625, 0.5), 5),
    # negative values
    ((0.375, -0.75, -0.5, -0.875), (-0.625, -0.375, -0.75, 0.25), None),
    ((0.125, -0.25, -0.25, 0.375), (0.125, 0.25, -0.25, 0.625), 2),
    ((-0.625, -0.75, -0.625, -0.5), (-0.625, -0.375, -0.75, -0.5), 3),
    ((0.125, 0.125, 0.5, 0.375), (0.125, 0.25, 0.25, 0.625), 5),
    ((-0.375, 0.25, 0.375, 0.5), (0.125, 0.25, 0.25, 0.625), 0),
    ((0.125, 0.25, 0.375, 0.5), (0.125, -0.375, 0.25, 0.625), 1),
    ((-0.25, -0.375, 0.375, 0.5), (-0.375, -0.25, -0.375, 0.625), 4),
]


def ops_inputs():
    """Build the six-discard rows, deriving the expected outcome from the
    source conditions; fail (as a test failure, not an exception) if a pair
    does not make exactly the conditions its row expects."""
    rows = []
    for index, (c, d, only) in enumerate(OPS_PAIRS):
        true_conds = [i for i, (_, f) in enumerate(OPS_CONDITIONS) if f(c, d)]
        expected_true = [] if only is None else [only]
        if true_conds != expected_true:
            rows.append(("ops-pair-%d" % index,
                         "conditions %s do not match the row's expectation %s"
                         % (true_conds, expected_true), None, None))
            continue
        if expected_true:
            rows.append(("ops-discard-%d" % index, None,
                         {'TEX0': list(c), 'TEX1': list(d)}, True))
        else:
            colour = [a + b for a, b in zip(c, d)]
            rows.append(("ops-survive", None,
                         {'TEX0': list(c), 'TEX1': list(d)}, (False, colour)))
    return rows


# --- Shape 5: two discards with different conditions ---
# if (c.x < d.x) discard; if (c.y < d.y) discard; o = c + d;
# Rows: neither true, only the first, only the second, both.
SHAPE_TWO = """
void main(float4 c : TEXCOORD0, float4 d : TEXCOORD1, out float4 o : COLOR)
{
    if (c.x < d.x) discard;
    if (c.y < d.y) discard;
    o = c + d;
}
"""
# (c, d, expected true conditions): the first two rows carry four distinct
# non-zero channels in c so the surviving colour is judged lane by lane.
TWO_ROWS = [
    ((0.125, 0.25, 0.375, 0.5), (0.125, 0.125, 0.125, 0.125), []),
    ((0.125, 0.25, 0.375, 0.5), (0.25, 0.125, 0.125, 0.125), [0]),
    ((0.125, 0.25, 0.375, 0.5), (0.125, 0.375, 0.125, 0.125), [1]),
    ((0.125, 0.25, 0.375, 0.5), (0.25, 0.375, 0.125, 0.125), [0, 1]),
    # for another operator or component in one of the conditions
    ((0.875, 0.5, 0.125, 0.125), (0.625, 0.5, 0.125, 0.25), []),
    ((0.625, 0.125, 0.875, 0.375), (0.375, 0.375, 0.25, 0.75), [1]),
    ((0.75, 0.75, 0.125, 0.625), (0.75, 0.125, 0.5, 0.375), []),
    ((-0.375, -0.25, 0.375, 0.5), (-0.625, -0.25, 0.125, 0.25), []),
    ((-0.375, 0.25, 0.375, 0.5), (0.125, 0.125, 0.125, 0.125), [0]),
    ((0.125, -0.375, 0.375, 0.5), (0.125, 0.125, 0.125, 0.125), [1]),
]


def two_inputs():
    rows = []
    for index, (c, d, expected_true) in enumerate(TWO_ROWS):
        true_conds = [i for i, cond in enumerate([
            lambda c, d: c[0] < d[0],
            lambda c, d: c[1] < d[1],
        ]) if cond(c, d)]
        if true_conds != expected_true:
            rows.append(("two-%d" % index,
                         "conditions %s do not match %s" % (true_conds, expected_true),
                         None, None))
            continue
        if expected_true:
            rows.append(("two-discard-%d" % index, None,
                         {'TEX0': list(c), 'TEX1': list(d)}, True))
        else:
            colour = [a + b for a, b in zip(c, d)]
            rows.append(("two-survive", None,
                         {'TEX0': list(c), 'TEX1': list(d)}, (False, colour)))
    return rows


# --- Shape 6: a nested discard with its own condition ---
# The outer if selects which varying feeds the inner discard's condition;
# the colour depends on the outer if.  Every path the control flow can
# skip kills, so the write after the block is reachable on all surviving
# paths (the rule fp_discard_nested_f.cg documents).
SHAPE_NESTED = """
void main(float4 c : TEXCOORD0, float4 d : TEXCOORD1, out float4 o : COLOR)
{
    if (c.x > 0.5) {
        if (c.y > 0.5) { discard; }
    } else {
        if (d.y > 0.5) { discard; }
    }
    o = (c.x > 0.5) ? c : d;
}
"""
# (c, d, expected): outer F -> discard iff d.y > 0.5, else o = d;
#                    outer T -> discard iff c.y > 0.5, else o = c.
# In the first four rows the condition of the arm NOT taken has the other
# outcome, so a program that tests the wrong one fails.  In the others both
# can have the same, and values equal to 0.5 tell > from >=.
NESTED_ROWS = [
    ((0.25, 0.125, 0.375, 0.5), (0.875, 0.75, 0.125, 0.625), "discard"),
    ((0.25, 0.75, 0.375, 0.5), (0.875, 0.25, 0.125, 0.625), [0.875, 0.25, 0.125, 0.625]),
    ((0.75, 0.25, 0.375, 0.5), (0.125, 0.875, 0.25, 0.625), [0.75, 0.25, 0.375, 0.5]),
    ((0.75, 0.875, 0.375, 0.5), (0.125, 0.25, 0.375, 0.625), "discard"),
    ((0.5, 0.125, 0.25, 0.5), (0.125, 0.5, 0.75, 0.625), [0.125, 0.5, 0.75, 0.625]),
    ((0.75, 0.5, 0.375, 0.25), (0.625, 0.125, 0.25, 0.5), [0.75, 0.5, 0.375, 0.25]),
    ((0.5, 0.25, 0.75, 0.25), (0.25, 0.625, 0.625, 0.625), "discard"),
    ((0.5, 0.75, 0.25, 0.375), (0.875, 0.5, 0.125, 0.625), [0.875, 0.5, 0.125, 0.625]),
    ((0.75, 0.5, 0.375, 0.25), (0.125, -0.75, 0.25, 0.625), [0.75, 0.5, 0.375, 0.25]),
    ((0.25, 0.875, 0.375, 0.5), (0.875, 0.75, 0.125, 0.625), "discard"),
    ((-0.75, 0.875, 0.375, 0.5), (0.875, -0.75, 0.125, 0.625), [0.875, -0.75, 0.125, 0.625]),
    ((0.75, -0.875, 0.375, 0.5), (0.125, 0.25, 0.625, 0.375), [0.75, -0.875, 0.375, 0.5]),
]


def nested_inputs():
    rows = []
    for index, (c, d, expected) in enumerate(NESTED_ROWS):
        outer = c[0] > 0.5
        inner = (c[1] > 0.5) if outer else (d[1] > 0.5)
        want_discard = inner
        if expected == "discard":
            if not want_discard:
                rows.append(("nested-%d" % index,
                             "conditions say survive, row expects discard", None, None))
                continue
            rows.append(("nested-discard-%d" % index, None,
                         {'TEX0': list(c), 'TEX1': list(d)}, True))
        else:
            if want_discard:
                rows.append(("nested-%d" % index,
                             "conditions say discard, row expects survive", None, None))
                continue
            rows.append(("nested-survive-%d" % index, None,
                         {'TEX0': list(c), 'TEX1': list(d)}, (False, expected)))
    return rows


def main():
    global COMPILER
    if len(sys.argv) < 2:
        print("Usage: discard_value_check.py <compiler> [shader-dir]")
        sys.exit(1)
    COMPILER = sys.argv[1]
    shader_dir = sys.argv[2] if len(sys.argv) > 2 else None

    total_pass = 0
    total_fail = 0
    all_failures = []

    # Shapes 1-3 and 5-6: inline sources
    for name, source, inputs in [
        ("discard-before-write", SHAPE_BEFORE, BEFORE_INPUTS),
        ("discard-after-write", SHAPE_AFTER, AFTER_INPUTS),
        ("discard-inside-if", SHAPE_IFELSE, IFELSE_INPUTS),
    ]:
        p, f, fails = check_shape(name, source, inputs)
        total_pass += p
        total_fail += f
        all_failures.extend(fails)
        has_discard = any(d for _, d, _ in inputs)
        has_survive = any(not d for _, d, _ in inputs)
        if not (has_discard and has_survive):
            all_failures.append("  %s: both outcomes do not occur in the test inputs" % name)
            total_fail += 1

    # Shape 4: six discards, from the corpus shader file
    if shader_dir:
        ops_path = os.path.join(shader_dir, "fp_discard_ops_f.cg")
        if os.path.exists(ops_path):
            with open(ops_path) as fh:
                SHAPE_OPS = fh.read()
            rows = ops_inputs()
            derived = [r for r in rows if r[1] is not None]
            for name, problem, _, _ in derived:
                all_failures.append("  %s: %s" % (name, problem))
                total_fail += 1
            good = [(r[2], True, None) if r[3] is True else (r[2], False, r[3][1])
                    for r in rows if r[1] is None]
            good_inputs = [(inp, exp_d, exp_c) for inp, exp_d, exp_c in good]
            p, f, fails = check_shape("six-discards", SHAPE_OPS, good_inputs)
            total_pass += p
            total_fail += f
            all_failures.extend(fails)
            has_discard = any(d for _, d, _ in good_inputs)
            has_survive = any(not d for _, d, _ in good_inputs)
            if not (has_discard and has_survive):
                all_failures.append("  six-discards: both outcomes do not occur")
                total_fail += 1
        else:
            all_failures.append("  six-discards: shader file not found: %s" % ops_path)
            total_fail += 1
    else:
        all_failures.append("  six-discards: shader directory not provided")
        total_fail += 1

    # Shapes 5 and 6
    for name, rows in [("two-discards", two_inputs()), ("nested-discard", nested_inputs())]:
        derived = [r for r in rows if r[1] is not None]
        for row in derived:
            all_failures.append("  %s: %s" % (row[0], row[1]))
            total_fail += 1
        good_inputs = [(r[2], True, None) if r[3] is True else (r[2], False, r[3][1])
                       for r in rows if r[1] is None]
        source = SHAPE_TWO if name == "two-discards" else SHAPE_NESTED
        p, f, fails = check_shape(name, source, good_inputs)
        total_pass += p
        total_fail += f
        all_failures.extend(fails)
        has_discard = any(d for _, d, _ in good_inputs)
        has_survive = any(not d for _, d, _ in good_inputs)
        if not (has_discard and has_survive):
            all_failures.append("  %s: both outcomes do not occur" % name)
            total_fail += 1

    if all_failures:
        for line in all_failures:
            print(line, file=sys.stderr)
    print("discard-value-check: %d passed, %d failed" % (total_pass, total_fail))
    sys.exit(1 if total_fail else 0)


if __name__ == "__main__":
    main()
