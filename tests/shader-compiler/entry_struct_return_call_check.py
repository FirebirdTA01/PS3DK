#!/usr/bin/env python3
"""`return helper(v);` from an entry point with a struct return type.

The entry point used to store no output for this shape and still exit 0: the
program computed its conditions and never wrote the colour.  Each case is
compiled twice, as written and with the result first assigned to a local
(`O r = helper(v); return r;`), which always worked.  The two containers must
be byte-identical, and the fragment cases are evaluated on inputs that take
both sides of their conditions.  A struct-valued return expression the
compiler cannot hand over is refused by name, never compiled to nothing.
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval

FP_OUT = "struct O { float4 c : COLOR; };\n"
FP_MAIN = "O main(float4 t : TEXCOORD0) { %s }\n"
VP_OUT = "struct O { float4 p : POSITION; float4 c : COLOR; };\n"
VP_MAIN = "O main(float4 t : POSITION) { %s }\n"

# name, stage, helper source, expected colour (fragment only)
CASES = [
    ("plain", "fp",
     "O f(float4 t) { O o; o.c = t * 2.0; return o; }",
     lambda t: [v * 2.0 for v in t]),
    ("conditional", "fp",
     "O f(float4 t) { O o; float4 d = t; if (t.x > 0.0) { d = t * 2.0; } o.c = d; return o; }",
     lambda t: [v * (2.0 if t[0] > 0.0 else 1.0) for v in t]),
    ("partial_field", "fp",
     "O f(float4 t) { O o = (O)0; o.c.rgb = t.xyz * 2.0; return o; }",
     lambda t: [t[0] * 2.0, t[1] * 2.0, t[2] * 2.0, 0.0]),
    ("loop_with_conditional", "fp",
     """O f(float4 t) {
    O o = (O)0;
    float3 d = float3(0.0, 0.0, 0.0);
    for (int i = 0; i < 2; i++) { if (t.x > 0.0) { d += t.yzw; } }
    o.c.rgb = d;
    return o;
}""",
     lambda t: ([t[1] * 2.0, t[2] * 2.0, t[3] * 2.0] if t[0] > 0.0 else [0.0] * 3) + [0.0]),
    ("vertex", "vp",
     "O f(float4 t) { O o; o.p = t; o.c = t * 2.0; return o; }",
     None),
]

# name, stage, complete source, diagnostic
REFUSALS = [
    ("cast_zero", "fp", FP_OUT + FP_MAIN % "return (O)0;", "entry-struct-return"),
    ("forwarded_twice", "fp",
     FP_OUT + "O f(float4 t) { O o; o.c = t; return o; }\nO g(float4 t) { return f(t); }\n" +
     FP_MAIN % "return g(t);", "entry-struct-return"),
]

INPUTS = [
    [-1.0, 0.5, 0.25, 1.0],
    [0.25, -0.5, 0.125, -1.0],
    [0.0, 0.75, -0.25, 0.5],
]


def compile_text(compiler, work, name, stage, text):
    source = work / (name + "." + stage + ".cg")
    output = work / (name + "." + stage + ".bin")
    output.unlink(missing_ok=True)
    source.write_text(text, encoding="utf-8")
    run = subprocess.run(
        [compiler, "-p", "sce_" + stage + "_rsx", "--emit-container", str(output), str(source)],
        capture_output=True, text=True, timeout=30)
    log = run.stdout + run.stderr
    (work / (name + "." + stage + ".log")).write_text(log, encoding="utf-8")
    return run.returncode, output.read_bytes() if output.exists() else b"", log


def run_checks(compiler, work):
    failures = []
    if not fp_eval.self_test():
        raise RuntimeError("FP evaluator self-test failed")
    for name, stage, helper, expected in CASES:
        head, entry = (FP_OUT, FP_MAIN) if stage == "fp" else (VP_OUT, VP_MAIN)
        direct = head + helper + "\n" + entry % "return f(t);"
        local = head + helper + "\n" + entry % "O r = f(t); return r;"
        rc, blob, log = compile_text(compiler, work, name, stage, direct)
        crc, cblob, clog = compile_text(compiler, work, name + "_local", stage, local)
        if crc != 0 or not cblob:
            failures.append("%s: local-variable control refused rc=%d: %s" % (name, crc, clog.strip()))
            continue
        if rc != 0 or not blob:
            failures.append("%s: refused rc=%d: %s" % (name, rc, log.strip()))
            continue
        if blob != cblob:
            failures.append("%s: container differs from the local-variable form" % name)
        if expected is not None:
            for t in INPUTS:
                want = [fp_eval.f32(v) for v in expected(t)]
                try:
                    got = fp_eval.evaluate(blob, {"TEX0": t})
                except fp_eval.Unmodelled as exc:
                    failures.append("%s: input %s not evaluable: %s" % (name, t, exc))
                    continue
                if got != want:
                    failures.append("%s: input %s returned %s, want %s" % (name, t, got, want))
        print("checked %s/%s" % (name, stage))
    for name, stage, text, diagnostic in REFUSALS:
        rc, blob, log = compile_text(compiler, work, name, stage, text)
        if rc != 1 or blob or diagnostic not in log:
            failures.append("%s: expected the named refusal, got rc=%d bytes=%d: %s" % (
                name, rc, len(blob), log.strip()))
        else:
            print("refused %s" % name)
    for failure in failures:
        print("FAIL: " + failure)
    print("entry-struct-return-call: " + ("FAIL (%d)" % len(failures) if failures else "PASS"))
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compiler")
    parser.add_argument("--work", type=Path, help="keep shader sources, containers and logs here")
    args = parser.parse_args()
    if args.work:
        args.work.mkdir(parents=True, exist_ok=True)
        return run_checks(args.compiler, args.work)
    with tempfile.TemporaryDirectory() as tmp:
        return run_checks(args.compiler, Path(tmp))


if __name__ == "__main__":
    sys.exit(main())
