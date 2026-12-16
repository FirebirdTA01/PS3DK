"""Prove that two fragment programs differ only in where their values are kept.

The compiler's last step gives the values of a finished program new registers
and lanes.  `compare(old, new)` follows every value in BOTH programs from its
writes to its reads, on its own decoding (fp_sources.py), and raises
Difference unless

  - both have the same instructions in the same order: every bit that is not a
    register, a write mask or a swizzle is equal, constants included;
  - each lane an instruction reads holds, in both programs, a value from the
    same set of writes (a set, since loops and conditional writes join paths);
  - each lane of a varying or a constant it reads is the same lane;
  - the colours and the depth hold the same values at the end.

A write to R(k) destroys both halves H(2k) and H(2k+1) and the other way round.
Nothing here is taken from the compiler's step.
"""

import struct

import fp_sources as F

LOST = 'lost'            # the other half of the register was written
COMPONENT = {0x01, 0x02, 0x03, 0x04, 0x08, 0x09, 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F, 0x10, 0x11}
DOT = {0x05: (3, 3), 0x06: (4, 4), 0x38: (2, 2), 0x2E: (2, 2, 1)}
SCALAR = {0x1A, 0x1B, 0x1C, 0x1D, 0x22, 0x23}
DIVIDE = {0x3A, 0x3B}
FETCH = {0x17: (4,), 0x18: (4,), 0x2F: (4, 1), 0x31: (4, 1), 0x19: (4, 4, 4)}   # at most these
OTHER = {0x39: (3,), 0x07: (4, 4), 0x3C: (4,), 0x13: (4,), 0x27: (4,), 0x24: (2,), 0x29: (2,),
         0x14: (1,), 0x25: (1,), 0x28: (1,), 0x2A: (1,)}
NONE = {0x00, 0x12, 0x3D, 0x3E}
SWIZZLE = 0xFF << 9
REGISTER = 0x3F << 2


class Difference(Exception):
    pass


def program(blob):
    """Instructions as (words, constant, successors); LOOP and BRK become edges."""
    raw, slot = [], 0
    for w, const in F.instructions(F.ucode_words(blob)):
        raw.append((list(w), const, slot))
        slot += 1 if const is None else 2
    at = {s: i for i, (_, _, s) in enumerate(raw)}
    at[slot] = len(raw)
    succ, loops = [{i + 1} for i in range(len(raw))], []
    for i, (w, _, _) in enumerate(raw):
        if w[2] >> 31 and (w[0] >> 24) & 0x3F == 3:
            end = at[(w[3] & 0x7FFFFFFF) // 4]
            loops.append((i, end))
            succ[end - 1].add(i + 1)
        elif w[2] >> 31 and (w[0] >> 24) & 0x3F != 0:
            raise Difference('instruction %d: a branch this check does not know' % i)
    for i, (w, _, _) in enumerate(raw):
        if w[2] >> 31 and (w[0] >> 24) & 0x3F == 0:
            succ[i].add(min(e for a, e in loops if a < i < e))
    return [(w, c, sorted(succ[i])) for i, (w, c, _) in enumerate(raw)]


def branch(w):
    return bool(w[2] >> 31)


def destination(w):
    op = (w[0] >> 24) & 0x3F
    if branch(w) or op in NONE or (w[0] >> 30) & 1:
        return None
    lanes = [l for l in range(4) if (w[0] >> 9) >> l & 1]
    return ('H' if (w[0] >> 7) & 1 else 'R', (w[0] >> 1) & 0x3F, lanes) if lanes else None


def flow(code):
    """Per instruction and at the end: (bank, register, lane) -> set of (instruction, which result)."""
    states = [None] * (len(code) + 1)
    states[0] = {}
    work = [0]
    while work:
        i = min(work)
        work.remove(i)
        if i == len(code):
            continue
        w, _, succ = code[i]
        now = dict(states[i])
        dst = destination(w)
        if dst:
            bank, reg, lanes = dst
            over = [('R', reg // 2)] if bank == 'H' else [('H', 2 * reg), ('H', 2 * reg + 1)]
            for b, r in over:
                for l in range(4):
                    if (b, r, l) in now:
                        now[b, r, l] = frozenset([LOST])
            conditional = (w[1] >> 18) & 7 != 7
            for l in lanes:
                mine = frozenset([(i, 0 if len(lanes) == 1 else l)])
                now[bank, reg, l] = mine | (now.get((bank, reg, l), frozenset(['unwritten'])) if conditional else frozenset())
        for s in succ:
            if states[s] is None:
                joined = now
            else:
                joined = {k: states[s].get(k, frozenset(['unwritten'])) | now.get(k, frozenset(['unwritten']))
                          for k in states[s].keys() | now.keys()}
            if joined != states[s]:
                states[s] = joined
                if s not in work:
                    work.append(s)
    return states


def reads(w, slot):
    """The (component read, lane of the result it belongs to) of one source."""
    op, lanes = (w[0] >> 24) & 0x3F, [l for l in range(4) if (w[0] >> 9) >> l & 1]
    sw = [(w[slot] >> (9 + 2 * l)) & 3 for l in range(4)]
    if op in COMPONENT or op in (0x15, 0x16) or (op in DIVIDE and slot == 1):
        return [(sw[l], l) for l in lanes]
    n = 1 if op in SCALAR or op in DIVIDE else (DOT.get(op) or FETCH.get(op) or OTHER.get(op) or ())[slot - 1:slot]
    if n == ():
        raise Difference('opcode %02x: its sources are not known here' % op)
    return [(sw[l], l) for l in range(n if isinstance(n, int) else n[0])]


def arity(op):
    if op in NONE:
        return 0
    if op == 0x3C:
        return 1
    if op not in F.ARITY:
        raise Difference('opcode %02x is not known here' % op)
    return F.ARITY[op]


def outputs(blob):
    """The registers the container says a colour or the depth is taken from."""
    sub = struct.unpack_from('>I', blob, 20)[0]
    half, depth = blob[sub + 19], blob[sub + 20]
    colours = [0] + [n + 1 for n in (1, 2, 3) if b'COLOR%d\0' % n in blob]
    cells = [(('H', 2 * r, l) if half else ('R', r, l)) for r in colours for l in range(4)]
    return cells + ([('R', 1, 2)] if depth else [])


def compare(old, new):
    """Return the number of instructions whose place changed; raise Difference."""
    a, b = program(old), program(new)
    if len(a) != len(b):
        raise Difference('%d instructions against %d' % (len(a), len(b)))
    fa, fb, moved = flow(a), flow(b), 0
    for i, ((wa, ca, sa), (wb, cb, sb)) in enumerate(zip(a, b)):
        name = 'instruction %d (%s / %s)' % (i, F.render(wa, i), F.render(wb, i)) if not branch(wa) else 'instruction %d' % i
        if ca != cb or sa != sb or branch(wa) != branch(wb):
            raise Difference(name + ': another constant or another path')
        if fa[i] is None:
            continue
        op, da, db = (wa[0] >> 24) & 0x3F, destination(wa), destination(wb)
        if branch(wa) or op in NONE:
            if wa != wb:
                raise Difference(name + ': not the same words')
            continue
        n = arity(op)
        keep = list(wa), list(wb)
        for w in keep:
            w[0] &= ~(0x3F << 1 | 0xF << 9)
            for slot in range(1, n + 1):
                w[slot] &= ~(SWIZZLE | (REGISTER if w[slot] & 3 == F.TEMP else 0))
        if keep[0] != keep[1]:
            raise Difference(name + ': more than registers, mask and swizzles changed')
        if (da is None) != (db is None) or (da and da[0] != db[0]):
            raise Difference(name + ': another kind of destination')
        la, lb = [l for l in range(4) if (wa[0] >> 9) >> l & 1], [l for l in range(4) if (wb[0] >> 9) >> l & 1]
        if la != lb:
            if len(la) != 1 or len(lb) != 1:
                raise Difference(name + ': a result of several lanes moved')
            if op not in COMPONENT and op not in DOT and op not in SCALAR and op not in DIVIDE:
                raise Difference(name + ': the lanes of this result have a meaning')
            if (wa[0] >> 8) & 1:
                raise Difference(name + ': a write of the condition code moved')
            test = (wa[1] >> 21) & 0xFF
            if (wa[1] >> 18) & 7 != 7 and len({(test >> 2 * l) & 3 for l in range(4)}) != 1:
                raise Difference(name + ': a write with a test per lane moved')
        moved += da != db
        for slot in range(1, n + 1):
            ra, rb = reads(wa, slot), reads(wb, slot)
            if len(ra) != len(rb):
                raise Difference(name + ': source %d reads another number of lanes' % slot)
            for (ka, _), (kb, _) in zip(ra, rb):
                if wa[slot] & 3 != F.TEMP:
                    if ka != kb:
                        raise Difference(name + ': source %d reads another lane' % slot)
                    continue
                va, vb = (f[i].get(('H' if (w[slot] >> 8) & 1 else 'R', (w[slot] >> 2) & 0x3F, k))
                          for f, w, k in ((fa, wa, ka), (fb, wb, kb)))
                if op in FETCH and (va is None or LOST in va or 'unwritten' in va):
                    continue        # a lane the fetch cannot be using
                if va is None or va != vb or LOST in va:
                    raise Difference(name + ': source %d gets %s instead of %s' % (
                        slot, vb and sorted(vb, key=str), va and sorted(va, key=str)))
    for cell in outputs(old):
        va, vb = fa[-1].get(cell), fb[-1].get(cell)
        if va is not None and LOST not in va and va != vb:
            raise Difference('%s%d.%s at the end holds %s instead of %s' % (
                cell[0], cell[1], 'xyzw'[cell[2]], vb and sorted(vb, key=str), sorted(va, key=str)))
    if outputs(old) != outputs(new):
        raise Difference('the colour or the depth is taken from another register')
    return moved
