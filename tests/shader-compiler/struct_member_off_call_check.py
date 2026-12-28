#!/usr/bin/env python3
"""A member read directly off a struct-returning helper's result (shape B).

`return helper(uv).colour;` reads a member off a call whose result is a
struct.  The call is inlined; the inliner hands the callee's tracked struct
fields back under the caller's destination, but only when a destination was
claimed for THAT call and the inliner installed the callee's returned local
on top of it.  A direct member-off-call has no local variable to claim, so
the IR builder claims a destination unique to the call expression, inlines
it, and reads the field back by its tracked name.

Each accepted shape is judged by VALUE against the local-variable form
(`S q = helper(uv); return q.c;`), which always worked: the two containers
must be byte-identical, and the fragment cases are evaluated on inputs that
take both sides of their conditions.  A member the helper does not return a
single tracked local for (a helper with two returned locals) is refused by name at the member access, never built twice and never
read from a stale entry left by an earlier call.
"""
import argparse
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval

# struct S { float4 c; float4 d; }; helper writes both fields asymmetrically.
TWO = ("struct S { float4 c; float4 d; };\n"
       "S one(float2 uv) { S s; s.c = float4(uv.x, uv.y, 0.25, 1.0); "
       "s.d = float4(uv.y, uv.x, 0.75, 0.5); return s; }\n")

FORWARD = TWO + "S fwd(float2 uv) { return one(uv); }\n"

# A struct inside the returned struct; the helper writes its inout argument.
NEST = ("struct S { float4 c; }; struct A { S a; };\n"
        "A f(inout float2 u) { A s; s.a.c = float4(u, 0.0, 1.0); u = u + float2(1.0, 2.0); return s; }\n")
INOUT = ("struct S { float4 c; float4 d; };\n"
         "S g(inout float2 u) { S s; s.c = float4(u, 0.0, 1.0); s.d = s.c; u = u + float2(1.0, 2.0); return s; }\n")

FP_MAIN = "float4 main(float2 uv : TEXCOORD0) : COLOR { %s }\n"
VP_MAIN = "O main(float4 t : POSITION) { %s }\n"
VP_MAIN_F4 = "float4 main(float4 t : POSITION) : POSITION { %s }\n"
VP_HEAD = "struct O { float4 p : POSITION; float4 c : COLOR; };\n"

# name, stage, helper source, entry body (direct), entry body (local), expected,
# byte_equal (True: the two containers must be byte-identical; False: judged by
# value only, the instruction order may differ between the two forms)
CASES = [
    ("member", "fp", TWO,
     "return one(uv).c;",
     "S q = one(uv); return q.c;",
     lambda t: [t[0], t[1], 0.25, 1.0], True),
    ("second_member", "fp", TWO,
     "return one(uv).d;",
     "S q = one(uv); return q.d;",
     lambda t: [t[1], t[0], 0.75, 0.5], True),
    ("two_calls_one_expr", "fp", TWO,
     "return one(uv).c + one(uv.yx).d;",
     "S q = one(uv); S r = one(uv.yx); return q.c + r.d;",
     lambda t: [t[0] + t[0], t[1] + t[1], 0.25 + 0.75, 1.0 + 0.5], True),
    ("swizzle_on_member", "fp", TWO,
     "return float4(one(uv).d.zyx, one(uv).c.w);",
     "S p = one(uv); return float4(p.d.zyx, p.c.w);",
     lambda t: [0.75, t[0], t[1], 1.0], False),
    ("call_arg_member_off_call", "fp",
     TWO + "float4 four(float4 v) { return v * 2.0; }\n",
     "return four(one(uv).c).x;",
     "S q = one(uv); return four(q.c).x;",
     lambda t: [t[0] * 2.0] * 4, True),
    ("nested_call_member", "fp", TWO,
     "return one(one(uv).d.xy).c;",
     "S q = one(one(uv).d.xy); return q.c;",
     lambda t: [t[1], t[0], 0.25, 1.0], False),
    # A nested struct member off the call.  The helper also writes its inout
    # argument, so a call that is never built shows in the result: the first
    # case returns only `u`, which is uv + (1, 2) if and only if f ran.
    ("nested_member_call_runs", "fp", NEST,
     "float2 u = uv; float4 a = f(u).a.c; return float4(u, 0.0, 1.0);",
     "float2 u = uv; A s = f(u); float4 a = s.a.c; return float4(u, 0.0, 1.0);",
     lambda t: [t[0] + 1.0, t[1] + 2.0, 0.0, 1.0], False),
    ("nested_member_value", "fp", NEST,
     "float2 u = uv; float4 a = f(u).a.c; return float4(u, 0.0, 1.0) + a;",
     "float2 u = uv; A s = f(u); float4 a = s.a.c; return float4(u, 0.0, 1.0) + a;",
     lambda t: [t[0] + 1.0 + t[0], t[1] + 2.0 + t[1], 0.0, 2.0], False),
    ("nested_member_swizzle", "fp", NEST,
     "float2 u = uv; return float4(f(u).a.c.yx, u);",
     "float2 u = uv; A s = f(u); return float4(s.a.c.yx, u);",
     lambda t: [t[1], t[0], t[0] + 1.0, t[1] + 2.0], False),
    # The same side effect in the single-level form.
    ("member_call_writes_inout", "fp", INOUT,
     "float2 u = uv; float4 a = g(u).c; return float4(u, 0.0, 1.0) + a;",
     "float2 u = uv; S s = g(u); float4 a = s.c; return float4(u, 0.0, 1.0) + a;",
     lambda t: [t[0] + 1.0 + t[0], t[1] + 2.0 + t[1], 0.0, 2.0], False),
    # One helper returns the result of another one.
    ("two_level_forward_alone", "fp", FORWARD,
     "return fwd(uv).c;",
     "S q = fwd(uv); return q.c;",
     lambda t: [t[0], t[1], 0.25, 1.0], True),
    ("two_level_forward_after_member", "fp", FORWARD,
     "float4 x = one(uv).c; return x * 2.0 + fwd(uv.yx).c;",
     "S p = one(uv); S q = fwd(uv.yx); return p.c * 2.0 + q.c;",
     lambda t: [2.0 * t[0] + t[1], 2.0 * t[1] + t[0], 0.75, 3.0], False),
    ("two_level_forward_vertex", "vp",
     "O one(float4 t) { O o; o.p = t; o.c = t * 2.0; return o; }\nO fwd(float4 t) { return one(t); }\n",
     "return fwd(t).p;",
     "O r = fwd(t); return r.p;",
     None, True),
    ("vertex", "vp",
     "O f(float4 t) { O o; o.p = t; o.c = t * 2.0; return o; }\n",
     "return f(t).p;",
     "O r = f(t); return r.p;",
     None, True),
]

# name, stage, complete source, diagnostic substring
REFUSALS = [
    ("two_distinct_returned_locals", "fp",
     "struct S { float4 c; float4 d; };\n"
     "S two(float2 uv, float pick) { S p; S r; if (pick > 0.0) { p.c = float4(1,0,0,1); return p; } "
     "else { r.c = float4(0,1,0,1); return r; } }\n"
     "float4 main(float4 pick : TEXCOORD1) : COLOR { return two(float2(0.3,0.6), pick.x).c; }",
     "must return one struct local of its own"),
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
    for name, stage, helper, direct_body, local_body, expected, byte_equal in CASES:
        if stage == "fp":
            head, main = TWO, FP_MAIN
            if helper != TWO:
                head = helper
            direct = head + main % direct_body
            local = head + main % local_body
        else:
            head, main = VP_HEAD, VP_MAIN_F4
            direct = head + helper + main % direct_body
            local = head + helper + main % local_body
        rc, blob, log = compile_text(compiler, work, name, stage, direct)
        crc, cblob, clog = compile_text(compiler, work, name + "_local", stage, local)
        if crc != 0 or not cblob:
            failures.append("%s: local-variable control refused rc=%d: %s" % (name, crc, clog.strip()))
            continue
        if rc != 0 or not blob:
            failures.append("%s: refused rc=%d: %s" % (name, rc, log.strip()))
            continue
        if byte_equal and blob != cblob:
            failures.append("%s: container differs from the local-variable form" % name)
        if expected is not None:
            # Both forms are judged: the local-variable form is the control,
            # and a control that is wrong itself proves nothing.
            for t in INPUTS:
                want = [fp_eval.f32(v) for v in expected(t)]
                for form, program in (("direct", blob), ("local", cblob)):
                    try:
                        got = fp_eval.evaluate(program, {"TEX0": t})
                    except fp_eval.Unmodelled as exc:
                        failures.append("%s (%s): input %s not evaluable: %s" % (name, form, t, exc))
                        continue
                    if got != want:
                        failures.append("%s (%s): input %s returned %s, want %s" % (name, form, t, got, want))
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
    print("struct-member-off-call: " + ("FAIL (%d)" % len(failures) if failures else "PASS"))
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
