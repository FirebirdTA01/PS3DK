#!/usr/bin/env python3
"""Equal texture reads in a fragment program are made once.

A source often reads one texture at one coordinate several times:
`tex2D(t, c).r + ...` and later `tex2D(t, c).g`, or a helper called with the
same position.  The compiler builds the program as before, then once more
with equal reads merged, and takes that form when it is not longer and needs
no more registers.  Above 17 registers it may need more of them when it is 5
percent faster by the measured cost of a register.

Two reads are equal only when the kind of read, the sampler, the coordinate
value (with its swizzle, sign and abs) and every further operand (the bias,
the level, the divide of a projective read) are the same, and the first one
is made on every path to the second.  So the sharpest control here is a pair
that differs in exactly ONE of these points: each such pair must stay two
reads.  Each merged case is also compiled with RSX_FP_TEX_MERGE=0, which must
give the number of reads the source has, and the plain `tex2D` cases are
evaluated by value with and without the step.  A merged form that needs a
register more is not taken below that count, and one that is as long as the plain program is.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources

TEXTURE_OPS = {0x17, 0x18, 0x19, 0x2F, 0x31}     # TEX, TXP, TXD, TXB, TXL

HEAD = ("float4 rd(sampler2D t, float2 p) { return tex2D(t, p); }\n"
        "float4 main(float2 c : TEXCOORD0, float4 q : TEXCOORD1, float4 p : TEXCOORD2,\n"
        "            float4 v : TEXCOORD3, uniform sampler2D s, uniform sampler2D u) : COLOR\n{\n%s\n}\n")

# name, body, reads without the step, reads with it, judged by value
MERGED = [
    ("same_read_twice",
     "float4 a = tex2D(s, c); float4 b = tex2D(s, c); return a * b + a;", 2, 1, True),
    ("other_lanes_of_the_same_read",
     "float r = tex2D(s, c).r; float g = tex2D(s, c).g; float b = tex2D(s, c).b;\n"
     "return float4(r + g, g * b, b - r, 1.0);", 3, 1, True),
    ("coordinate_expression_twice",
     "float4 a = tex2D(s, c * 2.0 + q.xy); float4 b = tex2D(s, c * 2.0 + q.xy); return a - b * 0.5;",
     2, 1, True),
    ("swizzled_coordinate_twice",
     "float4 a = tex2D(s, c.yx); float4 b = tex2D(s, c.yx); return a + b * q;", 2, 1, True),
    ("second_read_inside_an_if",
     "float4 a = tex2D(s, c); float4 r = a;\n"
     "if (q.x > 0.5) r = tex2D(s, c) * q;\nreturn r + a;", 2, 1, True),
    # A discard between the two reads: the first is made before it either way.
    ("discard_between",
     "float4 a = tex2D(s, c);\nif (a.x < q.x) discard;\nfloat4 b = tex2D(s, c); return a * b + a;", 2, 1, False),
    # A helper that reads, called once before the branches and once in each.
    ("helper_called_before_and_in_both_branches",
     "float4 a = rd(s, c); float4 r;\nif (q.x > 0.5) r = rd(s, c) * q; else r = rd(s, c) + q;\nreturn r + a;", 3, 1, True),
    # The merged form is as long as the plain one (the first result has to be
    # kept beside its changed copy) and still has a read less: taken.
    ("same_length_one_read_less",
     "float4 a = tex2D(s, c); a.x = a.y * q.x; return a * tex2D(s, c);", 2, 1, True),
    ("same_length_with_conditions",
     "float4 a = tex2D(s, c); if (q.x > 0.5) a = a * p;\n"
     "float4 b = tex2D(s, c); if (q.y > 0.5) b = b * v; return a + b;", 2, 1, True),
    # A loop that the compiler unrolls: its reads are ordinary reads.
    ("loop_with_a_fixed_count",
     "float4 r = q; for (int i = 0; i < 2; ++i) { r = r * tex2D(s, c) + p; } return r;", 2, 1, True),
    ("projective_twice",
     "float4 a = tex2Dproj(s, q.xyw); float4 b = tex2Dproj(s, q.xyw); return a * b + a;", 2, 1, False),
    ("biased_twice",
     "float4 a = tex2Dbias(s, q); float4 b = tex2Dbias(s, q); return a * b + a;", 2, 1, False),
    ("level_given_twice",
     "float4 a = tex2Dlod(s, q); float4 b = tex2Dlod(s, q); return a * b + a;", 2, 1, False),
    ("derivatives_given_twice",
     "float4 a = tex2D(s, q.xy, p.xy, p.zw); float4 b = tex2D(s, q.xy, p.xy, p.zw);\n"
     "return a * b + a;", 2, 1, False),
]

# name, body: two reads that differ in exactly one point and must stay two.
APART = [
    ("other_sampler",
     "float4 a = tex2D(s, c); float4 b = tex2D(u, c); return a * b + a;"),
    ("other_coordinate",
     "float4 a = tex2D(s, c); float4 b = tex2D(s, q.xy); return a * b + a;"),
    ("other_swizzle",
     "float4 a = tex2D(s, c); float4 b = tex2D(s, c.yx); return a * b + a;"),
    ("negated_coordinate",
     "float4 a = tex2D(s, c); float4 b = tex2D(s, -c); return a * b + a;"),
    ("abs_of_the_coordinate",
     "float4 a = tex2D(s, c); float4 b = tex2D(s, abs(c)); return a * b + a;"),
    ("other_kind_of_read",
     "float4 a = tex2D(s, q.xy); float4 b = tex2Dproj(s, q.xyw); return a * b + a;"),
    ("other_divide",
     "float4 a = tex2Dproj(s, q.xyw); float4 b = tex2Dproj(s, q.xyz); return a * b + a;"),
    ("other_bias",
     "float4 a = tex2Dbias(s, q); float4 b = tex2Dbias(s, q.xyzz); return a * b + a;"),
    ("other_level",
     "float4 a = tex2Dlod(s, q); float4 b = tex2Dlod(s, q.xyzz); return a * b + a;"),
    ("other_first_derivative",
     "float4 a = tex2D(s, q.xy, p.xy, p.zw); float4 b = tex2D(s, q.xy, p.yx, p.zw);\n"
     "return a * b + a;"),
    ("other_second_derivative",
     "float4 a = tex2D(s, q.xy, p.xy, p.zw); float4 b = tex2D(s, q.xy, p.xy, p.wz);\n"
     "return a * b + a;"),
    # A loop that stays a loop in the program: its reads are left alone.
    ("two_reads_in_a_loop_that_stays",
     "float4 a = 0; for (int i = 0; i < 32; ++i) { a = a * q + tex2D(s, c) * tex2D(s, c); }\n"
     "return a;"),
    ("coordinate_changed_between",
     "float2 k = c; float4 a = tex2D(s, k); k = k + q.xy; float4 b = tex2D(s, k); return a * b + a;"),
    # A helper that reads, called from two branches and nowhere before them:
    # neither read is made on every path to the other.  This pair is NOT what
    # proves that condition: the merge pass walks the arms in source order
    # and shares only from a block that comes earlier in the lowering's
    # order, where the else arm stands before the then arm, so the two stay
    # apart by that older rule as well (a compiler with the condition taken
    # out still gives two reads here).  `first_read_inside_an_if` below is
    # the pair that the condition alone keeps apart.
    ("helper_called_from_two_branches",
     "float4 r;\nif (q.x > 0.5) r = rd(s, c) * q; else r = rd(s, c) + q;\nreturn r;"),
    ("first_read_inside_an_if",
     "float4 r = q;\nif (q.x > 0.5) r = tex2D(s, c) * q;\nfloat4 b = tex2D(s, c); return r + b;"),
]

# name, body: the merged form needs one register more, because the first
# result is changed in place and must be kept as well.  Not taken: the program
# is the one with the step off.  (Measured on the PS3, two such programs were
# faster all the same; two are too few to make a rule from.)
NOT_TAKEN = [
    ("register_more_after_a_chain",
     "float4 o = tex2D(s, c); o = o * o + q; o = o * o + p; o = o * o + v; o = o * o + q;\n"
     "return o * tex2D(s, c);"),
    ("register_more_after_conditions",
     "float4 a = tex2D(s, c); if (q.x > 0.5) a = a * p; if (q.y > 0.5) a = a + v;\n"
     "if (q.z > 0.5) a = a * q; return a + tex2D(s, c);"),
]

INPUTS = [
    {"TEX0": [0.25, 0.75, 0.0, 1.0], "TEX1": [0.75, 0.5, 0.125, 2.0],
     "TEX2": [0.5, 2.0, -1.0, 0.25], "TEX3": [1.5, 0.125, 0.75, -0.5]},
    {"TEX0": [-0.5, 0.125, 0.0, 1.0], "TEX1": [0.25, -1.0, 0.5, 0.5],
     "TEX2": [-0.75, 0.5, 2.0, 1.0], "TEX3": [0.25, 3.0, -0.125, 0.5]},
    {"TEX0": [1.5, -0.25, 0.0, 1.0], "TEX1": [0.625, 0.75, -0.75, 4.0],
     "TEX2": [2.0, -0.5, 0.375, 1.5], "TEX3": [-1.0, 0.5, 0.25, 2.0]},
]


def texture(unit, s, t):
    """Stands for every texture: a different value for each unit and point."""
    return [s * 0.5 + unit, t * 0.25 - s, s * t + 0.125 * unit, 1.0 - s * 0.125]


def compile_text(compiler, work, name, text, setting):
    source = work / (name + ".cg")
    output = work / (name + ".bin")
    output.unlink(missing_ok=True)
    source.write_text(text, encoding="utf-8")
    env = dict(os.environ)
    env.pop("RSX_FP_TEX_MERGE", None)
    if setting is not None:
        env["RSX_FP_TEX_MERGE"] = setting
    run = subprocess.run(
        [compiler, "-p", "sce_fp_rsx", "--emit-container", str(output), str(source)],
        capture_output=True, text=True, timeout=60, env=env)
    return run.returncode, output.read_bytes() if output.exists() else b"", run.stdout + run.stderr


def shape(blob):
    """(texture reads, instructions, declared registers)."""
    instructions = list(fp_sources.instructions(fp_sources.ucode_words(blob)))
    reads = sum(1 for w, _ in instructions if (w[0] >> 24) & 63 in TEXTURE_OPS)
    program = int.from_bytes(blob[20:24], "big")
    return reads, len(instructions), blob[program + 18]


def run_checks(compiler, work):
    failures = []

    def build(name, body, setting):
        rc, blob, log = compile_text(compiler, work, name, HEAD % body, setting)
        if rc != 0 or not blob:
            failures.append("%s (RSX_FP_TEX_MERGE=%s): refused rc=%d: %s"
                            % (name, setting, rc, log.strip().splitlines()[-1:] or ""))
            return None
        return blob

    for name, body, reads_off, reads_on, by_value in MERGED:
        off, on = build(name, body, "0"), build(name, body, None)
        if off is None or on is None:
            continue
        s_off, s_on = shape(off), shape(on)
        if s_off[0] != reads_off:
            failures.append("%s: %d reads with the step off, the source has %d" % (name, s_off[0], reads_off))
        if s_on[0] != reads_on:
            failures.append("%s: %d reads with the step, want %d" % (name, s_on[0], reads_on))
        # The rule the step is taken by: not longer, and no more registers.
        if s_on[0] < s_off[0] and not (s_on[1] <= s_off[1] and s_on[2] <= s_off[2]):
            failures.append("%s: merged form taken although it is %d instructions and %d registers "
                            "against %d and %d" % (name, s_on[1], s_on[2], s_off[1], s_off[2]))
        if by_value:
            for inputs in INPUTS:
                try:
                    got = [fp_eval.evaluate(b, inputs, texture=texture) for b in (off, on)]
                except fp_eval.Unmodelled as exc:
                    failures.append("%s: not evaluable: %s" % (name, exc))
                    break
                if got[0] != got[1]:
                    failures.append("%s: input %s gives %s with the step, %s without"
                                    % (name, inputs, got[1], got[0]))
        print("merged %s: reads %d -> %d, instructions %d -> %d, registers %d -> %d"
              % (name, s_off[0], s_on[0], s_off[1], s_on[1], s_off[2], s_on[2]))

    for name, body in APART:
        off, on = build(name, body, "0"), build(name, body, None)
        forced = build(name, body, "2")
        if off is None or on is None or forced is None:
            continue
        for label, blob in (("with the step", on), ("with the step forced", forced)):
            if shape(blob)[0] != 2:
                failures.append("%s: %d reads %s, the two differ and must stay two"
                                % (name, shape(blob)[0], label))
        if on != off:
            failures.append("%s: the program differs from the one with the step off" % name)
        print("apart %s: reads %d" % (name, shape(on)[0]))

    for name, body in NOT_TAKEN:
        off, on, forced = build(name, body, "0"), build(name, body, None), build(name, body, "2")
        if off is None or on is None or forced is None:
            continue
        s_off, s_forced = shape(off), shape(forced)
        if not (s_forced[0] < s_off[0] and s_forced[2] > s_off[2]):
            failures.append("%s: the forced form is %d reads and %d registers against %d and %d; this case "
                            "must lose a read and need a register more" % (name, s_forced[0], s_forced[2],
                                                                         s_off[0], s_off[2]))
        if on != off:
            failures.append("%s: taken although it needs %d registers against %d"
                            % (name, shape(on)[2], s_off[2]))
        print("not taken %s: forced reads %d -> %d, registers %d -> %d"
              % (name, s_off[0], s_forced[0], s_off[2], s_forced[2]))

    # A program with an alphakill sampler keeps a read that nothing uses, so
    # the step is left out: same bytes as with the switch at 0, also forced,
    # and no report line.
    name = "alphakill_sampler"
    text = "#pragma alphakill s\n" + HEAD % MERGED[0][1]
    blobs = [compile_text(compiler, work, name + str(i), text, setting)
             for i, setting in enumerate(("0", None, "2"))]
    if any(rc != 0 or not blob for rc, blob, log in blobs):
        failures.append("%s: refused" % name)
    elif not (blobs[0][1] == blobs[1][1] == blobs[2][1]) or shape(blobs[0][1])[0] != 2:
        failures.append("%s: the step must be left out (two reads, one program for 0, default and 2)" % name)
    else:
        src = os.path.join(work, name + "-report.cg")
        with open(src, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        env = dict(os.environ)
        env["RSX_FP_TEX_MERGE"] = "2"
        env["RSX_FP_TEX_MERGE_REPORT"] = "1"
        p = subprocess.run([compiler, "-p", "sce_fp_rsx", "--emit-container",
                            os.path.join(work, name + "-report.fpo"), src],
                           capture_output=True, text=True, env=env)
        if p.returncode != 0:
            failures.append("%s: the report run was refused (rc=%d)" % (name, p.returncode))
        elif "texture reads:" in p.stderr:
            failures.append("%s: a trial ran: %s" % (name, p.stderr.strip().splitlines()[-1]))
        else:
            print("alphakill sampler: two reads, the step is left out")

    # Above 17 registers a register has a price: the same program with eight
    # repeated reads is worth one more, with four it is not.
    def chain(repeats):
        lanes = ("xxxx", "yyyy", "zzzz", "wwww")
        return ("float4 z0 = tex2D(s, p.xy);\n" +
                "".join("float4 z%d = tex2D(s, z%d.xy * .25 + p.zw);\n" % (i, i - 1) for i in range(1, 16)) +
                "float4 r = tex2D(s, c); r = r * q + p; r = r * v + q;\n" +
                "".join("r = (r + z%d) * .5;\n" % i for i in range(15, -1, -1)) +
                "".join("r += tex2D(s, c) * q.%s; r *= .5;\n" % lanes[i % 4] for i in range(repeats)) + "return r;")

    def time(blob):
        _, instructions, registers = shape(blob)
        return instructions * max(1000, 21640 // (384 // registers))

    for repeats, wanted in ((8, True), (4, False)):
        name = "register_price_%d_repeats" % repeats
        plain, forced, chosen = (build(name + tag, chain(repeats), setting)
                                 for tag, setting in (("-plain", "0"), ("-forced", "2"), ("-chosen", None)))
        if not (plain and forced and chosen):
            continue
        if shape(forced)[2] <= max(17, shape(plain)[2]) or (time(forced) * 105 <= time(plain) * 100) != wanted:
            failures.append("%s: %s against %s does not test the rule" % (name, shape(forced), shape(plain)))
        if chosen != (forced if wanted else plain):
            failures.append("%s: %s chosen out of %s and %s" % (name, shape(chosen), shape(plain), shape(forced)))
        if any(fp_eval.evaluate(plain, i, texture=texture) != fp_eval.evaluate(chosen, i, texture=texture) for i in INPUTS):
            failures.append("%s: another value" % name)
        print("%s: %s, merged %s, %s" % (name, shape(plain), shape(forced), "taken" if chosen == forced else "not taken"))

    # -O0 leaves the step out: the program is the one with the switch at 0.
    name, body = "same_read_twice_at_O0", MERGED[0][1]
    src = os.path.join(work, name + ".cg")
    with open(src, "w", encoding="utf-8", newline="\n") as f:
        f.write(HEAD % body)
    got = {}
    for tag, setting in (("on", None), ("off", "0")):
        env = dict(os.environ)
        env.pop("RSX_FP_TEX_MERGE", None)
        if setting:
            env["RSX_FP_TEX_MERGE"] = setting
        out = os.path.join(work, name + "-" + tag + ".fpo")
        p = subprocess.run([compiler, "-p", "sce_fp_rsx", "-O0", "--emit-container", out, src],
                           capture_output=True, text=True, env=env)
        got[tag] = open(out, "rb").read() if p.returncode == 0 else None
    if got["on"] is None or got["on"] != got["off"] or shape(got["on"])[0] != 2:
        failures.append("%s: -O0 must leave the step out (two reads, the program of the switch at 0)" % name)
    else:
        print("at -O0: two reads, equal to the program with the step off")

    # The evaluator must be able to tell the reads apart, or "equal by value"
    # above says nothing: the same program with another sampler is another value.
    a = build("witness_a", "float4 a = tex2D(s, c); float4 b = tex2D(s, c); return a * b + a;", "0")
    b = build("witness_b", "float4 a = tex2D(s, c); float4 b = tex2D(u, c); return a * b + a;", "0")
    if a and b and fp_eval.evaluate(a, INPUTS[0], texture=texture) == fp_eval.evaluate(b, INPUTS[0], texture=texture):
        failures.append("witness: the evaluator gives one value for two different samplers")

    for f in failures:
        print("FAIL: " + f)
    print("fp-merge-texture-reads: %s" % ("PASS" if not failures else "FAIL (%d)" % len(failures)))
    return 1 if failures else 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        return run_checks(args.compiler, Path(tmp))


if __name__ == "__main__":
    sys.exit(main())
