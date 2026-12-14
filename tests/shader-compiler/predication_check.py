"""No instruction in the program is predicated: every write is unconditional.

For the then-only rows of user-function-inline-control-flow-test.sh
(dead-branch-local-predication): a then-only local that dies before the join must leave NO
Select behind.  A row that asserts this on fp_sources' text cannot see it:
that decoder prints neither the condition test (hw[1] bits 18..20) nor the
condition-code write (hw[0] bit 8), so a container whose output MOV carries
NVFX_COND_FL - a write that never executes - decodes to the same text as an
unconditional one (review, block-then-param-cond-false.bin passed
the suite).  This reads the fields.

An instruction is predicated when its condition test is not NVFX_COND_TR
(7), or it writes the condition code (a compare feeding a later predicate).
OUT_NONE rows with a real opcode (a condition-register-only write, the
predicate half of a lowered select) are predication too; FENCBR's OUT_NONE
is not (it writes nothing by design and carries no condition).

usage: predication_check.py <container> [--control]

--control flips the condition test of the FIRST instruction that writes R0
to NVFX_COND_FL in the container bytes, writes <container>.condfl, and then
REQUIRES this check to reject it: exit 0 means the mutant was rejected, exit
1 means the predicate is too weak to see it.
"""
import hashlib
import os
import struct
import sys

sys.path.insert(0, __file__.rsplit("/", 1)[0] if "/" in __file__ else ".")
import fp_sources  # noqa: E402

_control_ran = False


def _log_guarded(blob):
    """Record that the guard judged this container (mutation-sweep support).

    When SCHED_GUARD_LOG is set, append the container's content SHA256 so the
    mutation sweep knows exactly which containers a check's guard reads, and
    can flip each one.  Inert when the variable is unset (normal test runs).
    """
    path = os.environ.get('SCHED_GUARD_LOG')
    if not path:
        return
    try:
        with open(path, 'a', encoding='ascii') as f:
            f.write(hashlib.sha256(blob).hexdigest() + '\n')
    except OSError:
        pass


def log_by_design(blob):
    """Record that this container is predicated BY DESIGN (mutation-sweep support).

    A fixture the check itself marks as predicated by design cannot be a
    mutation target: the check REQUIRES it to be predicated, so flipping its
    first R0 write cannot change the verdict - the mutant only adds a problem
    the fixture was already required to have.  When SCHED_BY_DESIGN_LOG is
    set, append the container's content SHA256 so the sweep classifies it as
    by-design (neither caught nor failed) instead of an escape.  Inert when
    the variable is unset (normal test runs).
    """
    path = os.environ.get('SCHED_BY_DESIGN_LOG')
    if not path:
        return
    try:
        with open(path, 'a', encoding='ascii') as f:
            f.write(hashlib.sha256(blob).hexdigest() + '\n')
    except OSError:
        pass


def check_container_and_control(blob, name, fail):
    """Check that blob has no predicated writes, and run the COND_FL control.

    Calls fail(message) if the container has predicated writes, or if the
    mutated container is not rejected for EXACTLY the mutation's reason.
    Records that a control ran ONLY when mutate() produced a mutant that this
    predicate rejected for its own reason; a container with no R0-writing
    instruction cannot exercise the control and does NOT count toward
    require_control_ran().
    """
    global _control_ran
    found = problems(blob)
    if found:
        fail("%s: predicated or condition-forming write: %s" % (name, "; ".join(found)))
        return
    try:
        mutant, index = mutate(blob)
    except SystemExit:
        # No R0-writing instruction; this container cannot exercise the
        # control.  It does NOT count as a control having run.
        return
    expected_prob = "instruction %d has condition test 0 (not TR): a predicated write" % index
    found_mutant = problems(mutant)
    if found_mutant != [expected_prob]:
        fail("%s: COND_FL control not rejected by reason: expected [%s], got %r"
             % (name, expected_prob, found_mutant))
    _control_ran = True


def require_control_ran(name, fail):
    """Fail if no COND_FL control ran for this checker."""
    global _control_ran
    if not _control_ran:
        fail("%s: no COND_FL control ran - the predication predicate is too weak to see a write that never executes" % name)
    _control_ran = False  # reset for the next checker

FENCBR = 0x3E
COND_TR = 7


def cond_test(w):
    return (w[1] >> 18) & 7


def problems(blob):
    words = fp_sources.ucode_words(blob)
    _log_guarded(blob)
    found = []
    for n, (w, _block) in enumerate(fp_sources.instructions(words)):
        op = (w[0] >> 24) & 0x3F
        if op == FENCBR:
            continue
        if cond_test(w) != COND_TR:
            found.append("instruction %d has condition test %d (not TR): a predicated write"
                         % (n, cond_test(w)))
        if (w[0] >> 8) & 1:
            found.append("instruction %d writes the condition code: a predicate is being formed" % n)
        if (w[0] >> 30) & 1:
            found.append("instruction %d is OUT_NONE with opcode 0x%02X: a condition-only write" % (n, op))
    return found


def mutate(blob):
    """Flip the first R0-writing instruction's condition test to FL (0).

    Returns (mutant, index) so the caller can require the rejection to name
    THIS instruction for THIS reason - a control rejected for an unrelated
    reason (a cc-write elsewhere, say) proves nothing (review).
    """
    ucode_off = struct.unpack_from(">8I", blob, 0)[7]
    words = fp_sources.ucode_words(blob)
    i = 0
    for n, (w, block) in enumerate(fp_sources.instructions(words)):
        op = (w[0] >> 24) & 0x3F
        dst = (w[0] >> 1) & 0x3F
        if op != FENCBR and not (w[0] >> 30) & 1 and dst == 0:
            new = w[1] & ~(7 << 18)          # COND_FL = 0
            out = bytearray(blob)
            struct.pack_into(">I", out, ucode_off + (i + 1) * 4, fp_sources.unswap(new))
            return bytes(out), n
        i += 4 + (4 if block is not None else 0)
    raise SystemExit("FAIL: no R0-writing instruction to mutate")


VP_PROFILE = 7003


def is_vp(blob):
    return len(blob) >= 4 and struct.unpack_from(">I", blob, 0)[0] == VP_PROFILE


def vp_problems(blob):
    """VP: the envelope inline_factor_check already carries - it refuses a
    condition test (hw[0] bit 13), condition update (14/29), saturate,
    indexed input, abs, relative const, a scalar-slot write, PROGRAM_END
    anywhere but the last row, and any vector opcode but MOV/MUL (an
    unmodelled program is a refusal, never a pass).  vp_words prints none of
    those fields, so a text row cannot see them (review)."""
    import inline_factor_check
    try:
        inline_factor_check.vp_envelope(blob)
    except inline_factor_check.Unmodelled as exc:
        return [str(exc)]
    return []


def vp_mutate(blob):
    """Set COND_TEST_ENABLE (hw[0] bit 13) on the first o0-writing instruction."""
    size, off = struct.unpack_from(">2I", blob, 24)
    for n in range(size // 16):
        w = list(struct.unpack_from(">4I", blob, off + n * 16))
        if (w[0] >> 30) & 1 and ((w[3] >> 2) & 0x1F) == 0:
            w[0] |= 1 << 13
            out = bytearray(blob)
            struct.pack_into(">4I", out, off + n * 16, *w)
            return bytes(out), n
    raise SystemExit("FAIL: no o0-writing VP instruction to mutate")


def main(argv):
    if len(argv) not in (2, 3) or (len(argv) == 3 and argv[2] != "--control"):
        raise SystemExit(__doc__)
    blob = open(argv[1], "rb").read()
    if is_vp(blob):
        if len(argv) == 3:
            # Two container mutations, each rejected for EXACTLY its own reason
            # (review - a text row could not see either): the first
            # o0 write predicated, and PROGRAM_END cleared on the last row.
            mutant, index = vp_mutate(blob)
            open(argv[1] + ".condtest", "wb").write(mutant)
            found = vp_problems(mutant)
            expected = "condition test at instruction %d" % index
            if found != [expected]:
                sys.stderr.write("FAIL: the VP condition-test control was not rejected for its own "
                                 "reason: expected [%s], got %r\n" % (expected, found))
                return 1
            print("control condtest rejected: " + expected)
            size, off = struct.unpack_from(">2I", blob, 24)
            last = off + size - 16
            noend = bytearray(blob)
            w3 = struct.unpack_from(">I", blob, last + 12)[0] & ~1
            struct.pack_into(">I", noend, last + 12, w3)
            open(argv[1] + ".noend", "wb").write(bytes(noend))
            found = vp_problems(bytes(noend))
            expected = "the final instruction does not carry PROGRAM_END"
            if found != [expected]:
                sys.stderr.write("FAIL: the VP no-END control was not rejected for its own reason: "
                                 "expected [%s], got %r\n" % (expected, found))
                return 1
            print("control noend rejected: " + expected)
            return 0
        found = vp_problems(blob)
        if found:
            sys.stderr.write("FAIL: " + "; ".join(found) + "\n")
            return 1
        print("no predicated write, no condition-code write (VP envelope)")
        return 0
    try:
        if len(argv) == 3:
            mutant, index = mutate(blob)
            open(argv[1] + ".condfl", "wb").write(mutant)
            found = problems(mutant)
            # The clean container had no problems (the caller checked it first);
            # the mutant must be rejected for EXACTLY the mutation and nothing
            # else, or the control is satisfied by an unrelated reason.
            expected = "instruction %d has condition test 0 (not TR): a predicated write" % index
            if found != [expected]:
                sys.stderr.write("FAIL: the COND_FL control was not rejected for its own reason: "
                                 "expected [%s], got %r\n" % (expected, found))
                return 1
            print("control condfl rejected: " + expected)
            return 0
        found = problems(blob)
    except fp_sources.ContainerError as exc:
        sys.stderr.write("FAIL: unmodelled: %s\n" % exc)
        return 1
    if found:
        sys.stderr.write("FAIL: " + "; ".join(found) + "\n")
        return 1
    print("no predicated write, no condition-code write")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
