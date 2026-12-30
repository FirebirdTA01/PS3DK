"""Numbers of a nested ?: beside a fixed are limited to 2.

Measured on the established compiler: in x * (i ? 3 : (j ? 4.0 : 1.0)) with a
fixed x the ?: is a fixed.  A fragment program limits every number in it to
-2..2, at any depth.  A vertex program does so only when all of them are known,
and an inner ?: between two whole numbers inside a decimal one counts as a
run-time int there, except in a division and beside the other arm of a ?:.
A condition that is known is decided first, and one number that is left is
rounded as if it stood there alone.  Beside a half nothing is limited.
"""
import itertools
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

import fp_eval
import vp_pow_vector_check as vp

RUN_TIME = 9.0
OVERLOADS = "float T(float v){return 1;}float T(half v){return 2;}float T(fixed v){return 3;}"


def trees():
    """I a whole number, F a decimal one, R a run-time int; (condition, a, b)."""
    pairs = list(itertools.product("IFR", repeat=2))
    for a, b in pairs:
        yield ("i", a, b)
        for leaf in "IFR":
            yield ("i", ("j", a, b), leaf)
            yield ("i", leaf, ("j", a, b))
    for a, b in itertools.combinations(pairs, 2):
        yield ("i", ("j",) + a, ("j",) + b)


def text(tree, numbers):
    if isinstance(tree, str):
        return "r" if tree == "R" else ("%d" if tree == "I" else "%d.0") % next(numbers)
    return "(%s?%s:%s)" % (tree[0], text(tree[1], numbers), text(tree[2], numbers))


def leaves(tree):
    return [tree] if isinstance(tree, str) else leaves(tree[1]) + leaves(tree[2])


def whole(tree):
    return "F" not in leaves(tree)


def known(tree, root):
    if isinstance(tree, str):
        return tree != "R"
    if whole(tree) and not whole(root):
        return False
    return known(tree[1], root) and known(tree[2], root)


def value(tree, numbers, conditions):
    """The chosen number; every leaf takes its number in the order of text()."""
    if isinstance(tree, str):
        return RUN_TIME if tree == "R" else float(next(numbers))
    a, b = value(tree[1], numbers, conditions), value(tree[2], numbers, conditions)
    return a if conditions[tree[0]] else b


# From the measurement, vertex programs: the rule above has to give these.
MEASURED = [(("i", ("j", "I", "I"), "I"), [2, 2, 2, 2]), (("i", ("j", "I", "I"), "F"), [3, 4, 5, 5]),
            (("i", "I", ("j", "F", "I")), [2, 2, 2, 2]), (("i", "F", ("j", "I", "R")), [3, 3, 4, 9]),
            (("i", ("j", "F", "F"), ("j", "I", "I")), [3, 4, 5, 6]), (("i", ("j", "F", "F"), ("j", "F", "I")), [2, 2, 2, 2])]
INPUTS = [(1, 1), (1, 0), (0, 1), (0, 0)]


def expected(tree, stage, kind="fixed"):
    limit = kind == "fixed" and (stage == "fp" or known(tree, tree))
    values = [value(tree, iter(range(3, 9)), {"i": i, "j": j}) for i, j in INPUTS]
    return [v if v == RUN_TIME or not limit else min(v, 2.0) for v in values]


def evaluate(compiler, stage, kind, expression, loop="", inputs=None):
    source = ("%s\nfloat4 main(float4 a:TEXCOORD0):%s{%s x=a.x;int i=(int)a.y,j=(int)a.z,r=(int)a.w;const int c=0;"
              "float v=0;%sv+=%s;return float4(v,0,0,0);}\n") % (
        OVERLOADS, "COLOR" if stage == "fp" else "POSITION", kind, loop, expression)
    with tempfile.TemporaryDirectory() as directory:
        src, output = Path(directory) / "s.cg", Path(directory) / "s.o"
        src.write_text(source, encoding="utf-8")
        run = subprocess.run([compiler, "-p", "sce_%s_rsx" % stage, "--emit-container", str(output), str(src)],
                             capture_output=True, text=True, timeout=30)
        if run.returncode or not output.exists():
            return "refused: " + (run.stdout + run.stderr).strip()[-200:]
        blob = output.read_bytes()
    result = []
    for a in inputs or [[1.0, float(i), float(j), RUN_TIME] for i, j in INPUTS]:
        lanes = fp_eval.evaluate(blob, {"TEX0": a}) if stage == "fp" else vp.evaluate(
            blob, {}, inputs={8: a}, binary32=True, predication=True, indexed_constants=True)[0]
        result.append(lanes[0])
    return result


# The type: 1 float, 2 half, 3 fixed.  A number with a suffix keeps its own.
TYPES = [("(i?3:(j?4.0:1.0))", None), ("(i?3.0:(j?4.0:(r?5:1.0)))", None), ("(i?(j?4.0f:1.0):3)", 1),
         ("(i?3.0:(j?4.0:1.0f))", 1), ("(i?(j?4.0h:1.0):3)", 2), ("(i?a.y:(j?4.0:1.0))", 1)]

# With x = 1, i = 0, j = r = 9 and c = 0 (vertex, fragment).  The vertex values are
# measured; in a fragment program the established compiler gives the same container
# as for the limited numbers.  None: not measured.
WHOLE = "(i?(j?3:4):5.0)"
FORMS = [("x*" + WHOLE, 5, 2), ("x+" + WHOLE, 6, 3), (WHOLE + "-x", 4, 1), ("(x*3<%s?1:0)" % WHOLE, 1, None),
         ("x/" + WHOLE, .5, .5), (WHOLE + "/x", 2, 2), ("(j?%s:x)" % WHOLE, 2, 2), ("(i?x:%s)" % WHOLE, 2, 2),
         ("(x/=%s)" % WHOLE, .5, .5), ("(x*=%s)" % WHOLE, 5, 2), ("x/(i?(r?3:r):5.0)", .2, None),
         ("x*(true?(i?3.0:4.0):(j?5:6))", 2, 2), ("x*(false?(i?3.0:4.0):5.0)", 1.9990234375, 1.9990234375),
         ("x*(c?r:5.0)", 1.9990234375, 1.9990234375), ("x*(true?.1:(i?1.0:2.0))", .099609375, .099609375),
         ("x*(!c?(i?3.0:4.0):(j?5:6))", 2, 2), ("x*((c<1&&true)?(i?3.0:4.0):(j?5:6))", 2, 2),
         ("x*(true?(i?3:4):r)", 2, 2), ("x*(false?r:(i?3:4))", 2, 2), ("x/(true?(i?3:4):r)", .5, .5),
         ("x*(1.0<2.0?(i?3.0:4.0):(j?5:6))", 2, 2), ("x*(i?(j?3.0:4.0):((1==1)?5:6))", 2, 2)]
LOOPS = [("(i?((d==1)?3.0:4.0):((d==1)?5:6))", 6), ("(i?((d==1)?(j?3:4):5.0):6.0)", 10)]
FORM_INPUT = [1.0, 0.0, 9.0, 9.0]


def main():
    compiler = sys.argv[1]
    for tree, want in MEASURED:
        assert expected(tree, "vp") == want, (tree, expected(tree, "vp"), want)
    jobs = [(stage, "fixed", "x*" + text(tree, iter(range(3, 9))), expected(tree, stage))
            for tree in trees() for stage in ("vp", "fp") if set(leaves(tree)) != {"R"}]
    jobs += [(stage, "half", "x*" + text(tree, iter(range(3, 9))), expected(tree, stage, "half"))
             for tree, _ in MEASURED for stage in ("vp", "fp")]
    jobs += [(stage, kind, "T(x*%s)" % e, [own if want is None else want] * 4)
             for e, want in TYPES for kind, own in (("fixed", 3), ("half", 2)) for stage in ("vp", "fp")]
    with ThreadPoolExecutor(2) as pool:
        got = list(pool.map(lambda job: evaluate(compiler, *job[:3]), jobs))
    failures = ["%s %s %s: %s, expected %s" % (*job[:3], g, job[3]) for job, g in zip(jobs, got) if g != job[3]]
    for e, vertex, fragment in FORMS:
        for stage, want in (("vp", vertex), ("fp", fragment)):
            if want is not None:
                jobs.append(e)
                value = evaluate(compiler, stage, "fixed", e, "", [FORM_INPUT])
                if isinstance(value, str) or not abs(value[0] - want) <= 1e-7:  # also for a NaN
                    failures.append("%s %s: %s, expected %s" % (stage, e, value, want))
    for e, want in LOOPS:
        jobs.append(e)
        value = evaluate(compiler, "vp", "fixed", "x*" + e, "for(int d=0;d<3;d++)", [FORM_INPUT])
        if value != [want]:
            failures.append("vp loop %s: %s, expected %s" % (e, value, want))
    for failure in failures[:20]:
        print("FAIL " + failure)
    print("nested-select-number: %d programs, %d failures" % (len(jobs), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    raise SystemExit(main())
