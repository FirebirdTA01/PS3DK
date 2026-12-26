"""Evaluate a straight-line NV40 fragment program numerically (binary32).

The existing value checkers are fixture-specific.  This one runs any program
built only from the ops it models, on caller-supplied inputs, and returns the
colour output, so two containers (ours and the established compiler's) can be compared
by VALUE when their bytes differ.  It refuses, with a reason, anything it does
not model rather than stepping over it:

  - reading a register lane that was never written, or a colour output whose
    four lanes were not all written (no lane defaults to zero); the one exception
    is a part named in `zero_parts`, which only removed_zero_loads makes from a
    checked second build;
  - a predicated instruction whose condition-code lane was never written, or
    a condition-code write of a NaN; branches and KIL;
  - reading an R lane after either of its H halves was written, or an H lane
    after its R register was written (H2k/H2k+1 alias Rk with an unmodelled
    lane layout, so every lane of the other bank goes stale until rewritten);
  - a reserved output-scale encoding (4);
  - an fp16 or fx12 instruction whose source values are not exactly
    representable at that precision (fx12: multiples of 1/1024 in [-2, 2);
    NaN and the infinities are binary16 values, a finite value past 65504
    is not).
    For representable sources the low-precision result equals the binary32
    one for the ops modelled here, so callers pick inputs in that domain and
    anything outside it stays unjudged rather than guessed;
  - any opcode outside MODELLED.

The condition-code register is modelled per lane: an instruction with the
condition-write bit (word 0 bit 8) stores its result lanes (after saturation
and any fp16 rounding) under its write mask, also when OUT_NONE; a condition
test (word 1 bits 18-20, swizzle bits 21-28) gates each destination lane on
the CC lane its swizzle selects.  RC and HC writes share this one register in
the encoding (no register-select bit differs between them).
Saturation, negate, absolute value, swizzles, write masks, inline constant
blocks, the instruction input selector and half-precision registers (values
rounded to binary16 on write) are modelled.  The colour output is R0, or H0
when the container's outputFromH0 byte (programOffset + 19) is set.
Arithmetic is rounded to binary32 after every operation; a result that
overflows the format is the signed infinity (IEEE round-to-nearest), in
binary32 and in binary16.  This is the IEEE model, not a hardware
measurement of the RSX's overflow.
"""
import math
import os
import struct

from fp_sources import CONST, INPUT, TEMP, ARITY, instructions, shared_lanes, source, ucode_words

MOV, MUL, ADD, MAD, DP3, DP4, MIN, MAX = 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x08, 0x09
SLT, SGE, SLE, SGT, SNE, SEQ = 0x0A, 0x0B, 0x0C, 0x0D, 0x0E, 0x0F
FRC, FLR, FENCBR, DP2 = 0x10, 0x11, 0x3E, 0x38
FENCTR = 0x3D   # texture fence: like FENCBR, no value effect
RCP = 0x1A   # nvfx_shader.h NVFX_FP_OP_OPCODE_RCP: scalar, reads the source's x lane
DIV = 0x3A   # NVFX_FP_OP_OPCODE_DIV (NV_fragment_program2 DIV): vector src0 / scalar src1.x
MODELLED = {MOV, MUL, ADD, MAD, DP3, DP4, MIN, MAX, SLT, SGE, SLE, SGT, SNE, SEQ, FRC, FLR, FENCBR, FENCTR, DP2, RCP, DIV}

# nvfx_shader.h NVFX_FP_OP_INPUT_SRC_*: POSITION 0x0, TC(n) = 0x4 + n for TEXCOORD0..9.
# A selector is only readable when the caller supplies that input; FACING
# (0xE) and the unnamed selectors stay unmodelled.
INPUT_SEL = {0x0: "WPOS", 0x3: "FOGC", 0x1: "COL0", 0x2: "COL1", 0x4: "TEX0", 0x5: "TEX1", 0x6: "TEX2",
             0x7: "TEX3", 0x8: "TEX4", 0x9: "TEX5", 0xA: "TEX6", 0xB: "TEX7", 0xC: "TEX8", 0xD: "TEX9"}


class Unmodelled(Exception):
    pass


class UndefinedValue(Unmodelled):
    """A consumed register lane was not written; distinct from unsupported ISA."""


def f32(x):
    # struct raises OverflowError only when x rounds to infinity in binary32
    # (a value that rounds to FLT_MAX packs); IEEE round-to-nearest gives
    # the signed infinity there.
    try:
        return struct.unpack('>f', struct.pack('>f', x))[0]
    except OverflowError:
        return math.copysign(math.inf, x)


def _const_floats(block):
    # ucode_words() already returns LOGICAL (unswapped) words, constants too.
    return [struct.unpack('>f', struct.pack('>I', w))[0] for w in block]


def f16(x):
    # As f32: binary16 overflow (past 65504 after rounding) is the signed infinity.
    try:
        return struct.unpack('<e', struct.pack('<e', x))[0]
    except OverflowError:
        return math.copysign(math.inf, x)


class _Regs:
    """Per-lane register file.  A lane is readable only once written and while
    not stale; H2k/H2k+1 alias Rk with an unmodelled bit layout, so a write to
    either bank marks EVERY lane of the other bank stale until rewritten."""

    def __init__(self, zero_temps=False, zero_parts=()):
        self.vals, self.defined, self.stale = {}, {}, {}
        self.zero_temps = zero_temps
        # part -> the first instruction from which it may read 0 unwritten
        self.zero_from = {}
        for bank, reg, lane, at in zero_parts:
            self.zero_from[bank, reg, lane] = min(at, self.zero_from.get((bank, reg, lane), at))
        self.at = 0            # the instruction that runs now
        self.written = set()   # every register that was written, in either view

    @staticmethod
    def _other_views(key):
        bank, reg = key
        return [('R', reg // 2)] if bank == 'H' else [('H', 2 * reg), ('H', 2 * reg + 1)]

    def _reads_zero(self, key, lane):
        if self.zero_temps and key[0] == 'R':
            return True
        start = self.zero_from.get((key[0], key[1], lane))
        if start is None or self.at < start:
            return False
        if any(other in self.written for other in self._other_views(key)):   # in any lane: not measured closer
            raise Unmodelled('%s%d.%s read unwritten after the other view of the register was written'
                             % (key + ('xyzw'[lane],)))
        return True

    def read(self, key, lanes, output=False):
        # output: the read of a result of the program, which no cut may fill
        for lane in lanes:
            if lane not in self.defined.get(key, ()) and (output or not self._reads_zero(key, lane)):
                raise UndefinedValue("%s%d.%s read before it was written" % (key + ("xyzw"[lane],)))
            if lane in self.stale.get(key, ()):
                raise Unmodelled("%s%d.%s read after its aliased bank was written" % (key + ("xyzw"[lane],)))
        return self.vals.get(key, [0.0] * 4)

    def write(self, key, mask, res):
        cur = self.vals.get(key, [0.0] * 4)
        lanes = [i for i in range(4) if mask & (1 << i)]
        self.vals[key] = [res[i] if i in lanes else cur[i] for i in range(4)]
        self.defined.setdefault(key, set()).update(lanes)
        self.stale.setdefault(key, set()).difference_update(lanes)
        if not lanes:
            return
        self.written.add(key)
        bank, reg = key
        for lane in lanes:
            for other, r, l in shared_lanes(bank, reg, lane):
                if self.defined.get((other, r)):
                    self.stale.setdefault((other, r), set()).add(l)


def _read(w, slot, regs, inputs, const, lanes):
    s = source(w, slot)
    swz = s["swizzle"]
    comps = [(swz >> (2 * i)) & 3 for i in range(4)]
    if s["type"] == TEMP:
        key = ('H' if s["half"] else 'R', s["reg"])
        v = regs.read(key, sorted({comps[i] for i in lanes}))
    elif s["type"] == INPUT:
        sel = (w[0] >> 13) & 0xF
        name = INPUT_SEL.get(sel)
        if name is None or name not in inputs:
            raise Unmodelled("input selector %#x not supplied" % sel)
        v = inputs[name]
    elif s["type"] == CONST:
        if const is None:
            raise Unmodelled("const source without a block")
        v = _const_floats(const)
    else:
        raise Unmodelled("source type %d" % s["type"])
    out = [v[comps[i]] if i in lanes else 0.0 for i in range(4)]
    if s["abs"]:
        out = [abs(x) for x in out]
    if s["negate"]:
        out = [-x for x in out]
    return out


def _op(opc, a, b, c):
    cmp = {SLT: lambda x, y: x < y, SGE: lambda x, y: x >= y, SLE: lambda x, y: x <= y,
           SGT: lambda x, y: x > y, SNE: lambda x, y: x != y, SEQ: lambda x, y: x == y}
    if opc == MOV:
        return a
    if opc == MUL:
        return [f32(x * y) for x, y in zip(a, b)]
    if opc == ADD:
        return [f32(x + y) for x, y in zip(a, b)]
    if opc == MAD:
        return [f32(f32(x * y) + z) for x, y, z in zip(a, b, c)]
    if opc in (DP2, DP3, DP4):
        n = {DP2: 2, DP3: 3, DP4: 4}[opc]
        acc = 0.0
        for i in range(n):
            acc = f32(acc + f32(a[i] * b[i]))
        return [acc] * 4
    if opc in (MIN, MAX):
        # The RSX's MIN/MAX of a NaN is not measured (Python's min/max would
        # give an operand-order-dependent answer), so a NaN operand lane is
        # refused, never guessed.
        bad = [x for x in list(a) + list(b) if math.isnan(x)]
        if bad:
            raise Unmodelled("%s of a NaN (RSX result not measured)" % ("MIN" if opc == MIN else "MAX"))
        if opc == MIN:
            return [min(x, y) for x, y in zip(a, b)]
        return [max(x, y) for x, y in zip(a, b)]
    if opc in cmp:
        return [1.0 if cmp[opc](x, y) else 0.0 for x, y in zip(a, b)]
    if opc in (FRC, FLR):
        # The RSX's FRC/FLR of a NaN or an infinity is not measured, and
        # math.floor raises on them (ValueError, OverflowError) - so a
        # non-finite source lane is refused with a reason, never guessed.
        # Unread lanes are 0.0 (_read), so this sees only lanes the op reads.
        bad = [x for x in a if not math.isfinite(x)]
        if bad:
            raise Unmodelled("%s of a non-finite value %r (RSX result not measured)"
                             % ("FRC" if opc == FRC else "FLR", bad[0]))
        if opc == FRC:
            return [f32(x - math.floor(x)) for x in a]
        return [float(math.floor(x)) for x in a]
    if opc == DIV:
        y = b[0]
        # IEEE: NaN / anything is NaN, 0 / 0 is NaN, x / +-0 is the signed infinity.
        return [f32(x / y) if y != 0 else
                (math.nan if x == 0 or math.isnan(x) else math.copysign(math.inf, x) * math.copysign(1, y))
                for x in a]
    if opc == RCP:
        x = a[0]
        return [f32(1.0 / x) if x != 0 else math.copysign(math.inf, x)] * 4
    raise Unmodelled("opcode %#x" % opc)


_CC_TEST = {0: lambda x: False, 1: lambda x: x < 0, 2: lambda x: x == 0, 3: lambda x: x <= 0,
            4: lambda x: x > 0, 5: lambda x: x != 0, 6: lambda x: x >= 0, 7: lambda x: True}


def _patch_sites(blob):
    """For each parameter, in the order of the table, the byte offsets in the
    microcode of the value blocks that the parameter fills."""
    count, table = struct.unpack_from('>2I', blob, 12)
    sites = []
    for i in range(count):
        entry = struct.unpack_from('>I', blob, table + 48 * i + 24)[0]
        n = struct.unpack_from('>I', blob, entry)[0] if entry else 0
        sites.append(sorted(struct.unpack_from('>%dI' % n, blob, entry + 4)) if n else [])
    return sites


def _patched_blocks(blob):
    """Byte offsets, in the microcode, of the value blocks that uniforms fill."""
    return {at for sites in _patch_sites(blob) for at in sites}


def _full_zero_load(w, const, block, patched):
    """(bank, register, lanes) when the instruction is nothing but a load of a
    fixed +0 into a register: MOV from its own value block, every written lane
    +0, no condition, no condition code written, a destination, no saturation,
    no scale, no negation, and the block is not one a uniform fills.  Else None."""
    if (w[2] >> 31) or (w[0] >> 24) & 0x3F != MOV or const is None or (w[1] & 3) != CONST:
        return None
    if w[0] & (1 << 31 | 1 << 30 | 1 << 8):
        return None
    if (w[1] >> 18) & 7 != 7 or (w[1] >> 17) & 1 or (w[2] >> 28) & 7:
        return None
    if block in patched:
        return None
    lanes = [lane for lane in range(4) if (w[0] >> (9 + lane)) & 1]
    if not lanes or any(const[(w[1] >> (9 + 2 * lane)) & 3] != 0 for lane in lanes):
        return None
    return ('H' if (w[0] >> 7) & 1 else 'R', (w[0] >> 1) & 0x3F, lanes)


def zero_loads(blob):
    """(bank, register, lanes) of every instruction that is nothing but a load of a fixed +0."""
    found, at, patched = [], 0, _patched_blocks(blob)
    for w, const in instructions(ucode_words(blob)):
        load = _full_zero_load(w, const, at + 16, patched)
        if load is not None:
            found.append(load)
        at += 32 if const is not None else 16
    return found


class ZeroLoadCuts(frozenset):
    """(bank, register, lane, at): the part may read 0 unwritten from instruction
    `at` of the program on, where its load of +0 stood.  Made only by
    removed_zero_loads."""


class NotTheSameProgram(Exception):
    pass


def removed_zero_loads(kept, blob):
    """`kept` is the source of `blob` built with RSX_FP_ZERO_LOADS=0.  Checks
    that `blob` is `kept` without some instructions that are nothing but loads
    of a fixed +0, and that nothing else differs; raises NotTheSameProgram
    otherwise.  Returns the parts those loads wrote, each with the place where
    the load stood: the only parts that evaluate() may let `blob` read
    unwritten, and only from that place on."""
    a, b = (list(instructions(ucode_words(x))) for x in (kept, blob))
    if any((w[2] >> 31) for w, _ in a):
        if [(list(w), c) for w, c in a] != [(list(w), c) for w, c in b]:
            raise NotTheSameProgram('a program with a branch or a loop must not change')
        return ZeroLoadCuts()
    patched, cuts, j, at, now, moved = _patched_blocks(kept), set(), 0, 0, 0, {}
    for i, (w, const) in enumerate(a):
        block = at + 16
        at += 32 if const is not None else 16
        if j < len(b) and (list(w), const) == (list(b[j][0]), b[j][1]):
            moved[block] = now + 16        # where the value block of a kept instruction stands now
            now += 32 if const is not None else 16
            j += 1
            continue
        load = _full_zero_load(w, const, block, patched)
        if load is None:
            raise NotTheSameProgram('instruction %d of the kept program is gone and is not a load of +0' % i)
        if (load[0], load[1]) in (('R', 0), ('H', 0), ('H', 1)):
            raise NotTheSameProgram('instruction %d of the kept program is gone and loads into R0' % i)
        cuts.update((load[0], load[1], lane, j) for lane in load[2])
    if j != len(b):
        raise NotTheSameProgram('the program has instructions that the kept one has not')
    # Every parameter must fill, in the program, the blocks of the same
    # instructions as in the kept one: a block that stayed where an instruction
    # in front of it went, or a parameter without its blocks, is a fault.
    before, after = _patch_sites(kept), _patch_sites(blob)
    if len(before) != len(after):
        raise NotTheSameProgram('the parameter tables differ')
    for i, (old, new) in enumerate(zip(before, after)):
        if any(at not in moved for at in old) or sorted(moved[at] for at in old) != new:
            raise NotTheSameProgram('parameter %d does not fill the same instructions as in the kept program' % i)
    return ZeroLoadCuts(cuts)


class Built(bytes):
    """A program together with the cuts that its second build names.  Nothing
    reads them by itself: pass `zero_parts=blob.zero_parts` to evaluate()."""
    zero_parts = ZeroLoadCuts()


def with_cuts(blob, cuts):
    out = Built(blob)
    out.zero_parts = cuts
    return out


def _check_regions(prog, at_slot):
    """Refuse an IF with impossible targets, and an IF or a LOOP that crosses the
    end of a part around it, also of one that these inputs do not run."""
    heads, parts = [], []                 # (at, end); [first, end) of each part
    for at, (w, _, _) in enumerate(prog):
        op = (w[0] >> 24) & 0x3F
        if not (w[2] >> 31) & 1 or op not in (0x02, 0x03):
            continue
        targets = [t & 0x7FFFFFFF for t in (w[2:4] if op == 0x02 else w[3:4])]
        if any(t % 4 or t // 4 not in at_slot for t in targets):
            if op == 0x03:
                continue                  # refused where it runs
            raise Unmodelled("IF target %d/%d is not an instruction" % tuple(targets))
        stops = [at_slot[t // 4] for t in targets]
        if op == 0x02 and not at < stops[0] <= stops[1]:
            raise Unmodelled("IF targets out of order")
        heads.append((at, stops[-1]))
        parts.append((at + 1, stops[0]))
        if op == 0x02:
            parts.append((stops[0], stops[1]))
    for at, end in heads:
        if any(first <= at < stop < end for first, stop in parts):
            raise Unmodelled("IF or LOOP crosses the end of the part around it")


def evaluate(blob, inputs, *, scalar_kill=False, zero_temps=False, out_lanes=(0, 1, 2, 3), color=0,
             texture=None, zero_parts=(), lane_ops=None, extra_ops=None, output=None):
    """Run the program; `inputs` maps 'TEX0'.. / 'COL0' to 4-float lists. Returns COLOR<color>.

    `out_lanes` names the colour lanes the program defines (a float2 output writes
    only x and y); only those are read, and each must have been written."""
    # output: another place to read the result from than the colour, for example
    # ('R', 1) with out_lanes=(2,) for the depth.
    # texture: opt-in for TEX, a function (unit, s, t) -> 4 floats that stands for
    # every 2D texture; without it a texture read is Unmodelled.
    # lane_ops: opt-in stand-ins for opcodes this file does not model, for a
    # comparison of two programs with each other (never against expected
    # values): {opcode: function(x, y, z) -> float}, called once for each lane
    # the instruction writes, with that lane's operands only.  A stand-in gets
    # no other lane, so it cannot read one that the instruction did not read
    # (those are handed on as 0.0, and a list-taking stand-in that read lane x
    # for a write to w once gave a wrong 0 without any error).
    # extra_ops: opt-in opcodes with their real arithmetic, {opcode: (reads, op)}.
    # reads(lanes) gives, for each operand, the lanes the opcode reads when it
    # writes `lanes`; op(*operands) gives the 4-float result.
    # zero_temps: an R temp never written reads 0 (measured on the hardware
    # model the established compiler relies on: a loop's induction variable and
    # accumulators start unwritten).  Off by default, so a read of an unwritten
    # temp stays a finding everywhere else.
    # zero_parts: the parts that may read 0 although the program did not write
    # them, each from the instruction on where its load of +0 stood: what
    # removed_zero_loads returned for this program and its second build.  Every
    # other such read is a finding, and so is one before that place, or one
    # after the other view of the same register was written.
    if zero_parts and not isinstance(zero_parts, ZeroLoadCuts):
        raise TypeError('zero_parts comes from removed_zero_loads')
    regs = _Regs(zero_temps, zero_parts)
    cc = [None] * 4
    ended = False
    # The program with each instruction's slot (16 bytes, constants included):
    # a LOOP's target is the dword index of the first instruction after its
    # body, i.e. slot * 4.
    prog, slot = [], 0
    for w, const in instructions(ucode_words(blob)):
        prog.append((w, const, slot))
        slot += 2 if const is not None else 1
    at_slot = {s: i for i, (_, _, s) in enumerate(prog)}
    _check_regions(prog, at_slot)

    def run():
        # LOOP {count, init, step} repeats the instructions up to its target
        # `count` times; BRK (EQ0.x etc.) leaves the innermost loop when its
        # CC test passes.  No ENDLOOP instruction exists; the target closes
        # the body.  The loop counter is not readable, so init/step only
        # matter through the count.
        # IF {else, end}: CC test true: the instructions up to `else`, then on
        # at `end`; false: on at `else`.  Without an ELSE part both are equal.
        pc, loops, steps = 0, [], 0
        ifs = []          # [else, end] of each IF whose first part runs
        def close():
            nonlocal pc
            while ifs and pc == ifs[-1][0]:
                pc = ifs.pop()[1]
            while loops and pc == loops[-1][1]:
                if loops[-1][2] > 0:
                    loops[-1][2] -= 1
                    pc = loops[-1][0]
                    return
                loops.pop()
        while pc < len(prog):
            steps += 1
            if steps > 2000000:
                raise Unmodelled("loop did not terminate within the step budget")
            w, const, _ = prog[pc]
            regs.at = pc
            if (w[2] >> 31) & 1:
                bop = (w[0] >> 24) & 0x3F
                if bop == 0x03:
                    count = (w[2] >> 2) & 0xFF
                    init, step = (w[2] >> 10) & 0xFF, (w[2] >> 19) & 0xFF
                    # Only the measured form is modelled: init 0, step 1.  A
                    # step-0 loop (the outer loop of the established compiler's 256-trip
                    # nest) or another init is refused until its counter
                    # semantics are measured (review, FP-LOOP-DESIGN-R1).
                    if init != 0 or step != 1:
                        raise Unmodelled("LOOP {%d, %d, %d}: only init 0 / step 1 is modelled" % (count, init, step))
                    target = (w[3] & 0x7FFFFFFF)
                    if target % 4 or target // 4 not in at_slot:
                        raise Unmodelled("LOOP target %d is not an instruction" % target)
                    end = at_slot[target // 4]
                    if end <= pc:
                        raise Unmodelled("LOOP target before the LOOP")
                    if count == 0:
                        pc = end
                    else:
                        loops.append([pc + 1, end, count - 1])
                        pc += 1
                elif bop == 0x00:
                    if not loops:
                        raise Unmodelled("BRK outside a loop")
                    cond = (w[1] >> 18) & 7
                    swz = [(w[1] >> (21 + 2 * i)) & 3 for i in range(4)]
                    if len(set(swz)) != 1:
                        raise Unmodelled("non-scalar BRK condition")
                    v = cc[swz[0]]
                    if cond not in (0, 7) and v is None:
                        raise UndefinedValue("BRK tests unwritten CC")
                    if cond == 7 or (cond != 0 and _CC_TEST[cond](v)):
                        pc = loops.pop()[1]
                        ifs[:] = [x for x in ifs if x[0] > pc]   # the IFs left with the loop
                    else:
                        pc += 1
                elif bop == 0x02:
                    cond = (w[1] >> 18) & 7
                    swz = [(w[1] >> (21 + 2 * i)) & 3 for i in range(4)]
                    if len(set(swz)) != 1:
                        raise Unmodelled("non-scalar IF condition")
                    els, end = (at_slot[(t & 0x7FFFFFFF) // 4] for t in w[2:4])   # _check_regions
                    v = cc[swz[0]]
                    if cond not in (0, 7) and v is None:
                        raise UndefinedValue("IF tests unwritten CC")
                    if cond == 7 or (cond != 0 and _CC_TEST[cond](v)):
                        if els != end:
                            ifs.append([els, end])
                        pc += 1
                    else:
                        pc = els
                else:
                    raise Unmodelled("branch instruction %#x" % bop)
                close()
                continue
            yield w, const
            pc += 1
            close()

    for w, const in run():
        opc = (w[0] >> 24) & 0x3F
        if opc == 0x12 and scalar_kill:
            # Opt-in for the scalar-broadcast CC form. Other KIL encodings
            # remain unjudged; None means this fragment was discarded.
            cond = (w[1] >> 18) & 7
            swz = [(w[1] >> (21 + 2 * i)) & 3 for i in range(4)]
            if len(set(swz)) != 1:
                raise Unmodelled("non-scalar KIL predicate")
            value = cc[swz[0]]
            if cond not in (0, 7) and value is None:
                raise UndefinedValue("KIL tests unwritten CC")
            if cond == 7 or (cond != 0 and _CC_TEST[cond](value)):
                return None
            if w[0] & 1:
                ended = True
                break
            continue
        is_tex = opc == 0x17 and texture is not None
        extra = None if is_tex or opc in MODELLED else (extra_ops or {}).get(opc)
        stand_in = None if is_tex or extra or opc in MODELLED else (lane_ops or {}).get(opc)
        if opc not in MODELLED and not is_tex and extra is None and stand_in is None:
            raise Unmodelled("opcode %#x" % opc)
        if opc not in (FENCBR, FENCTR):
            cond = (w[1] >> 18) & 7
            ccswz = [(w[1] >> (21 + 2 * i)) & 3 for i in range(4)]
            cc_write = (w[0] >> 8) & 1
            prec = (w[0] >> 22) & 3
            if prec == 3:
                raise Unmodelled("precision 3")
            # the scale field is 3 bits (28-30): 1-3 multiply by 2/4/8, 5-7
            # divide by 2/4/8, 4 is reserved.  Applied to the result before
            # saturation (the compiler folds `x * 2` into the producer).
            _scale = {0: 1.0, 1: 2.0, 2: 4.0, 3: 8.0, 5: 0.5, 6: 0.25, 7: 0.125}.get((w[2] >> 28) & 7)
            if _scale is None:
                raise Unmodelled("output scale %d" % ((w[2] >> 28) & 7))
            # only arithmetic that works lane by lane: KIL and the texture
            # reads have an effect or operands of their own, and their own options
            if stand_in is not None and (opc not in ARITY or opc in (0x12, 0x17, 0x18, 0x19, 0x2F, 0x31)):
                raise Unmodelled("stand-in for opcode %#x, which is no lane-by-lane arithmetic" % opc)
            n = 1 if is_tex else ARITY.get(opc, 0)
            out_none = (w[0] >> 30) & 1
            mask = (w[0] >> 9) & 0xF
            if out_none and not cc_write:
                lanes = []
            elif opc in (DP2, DP3, DP4):
                lanes = list(range({DP2: 2, DP3: 3, DP4: 4}[opc]))
            else:
                lanes = [i for i in range(4) if mask & (1 << i)]
            # a scalar operand reads lane x of its (swizzled) source: RCP's
            # only source, DIV's divisor
            read_lanes = {1: [0] if opc == RCP else [0, 1] if is_tex else lanes, 2: [0] if opc == DIV else lanes, 3: lanes}
            if extra is not None:
                read_lanes = dict(enumerate(extra[0](lanes), 1))
                n = len(read_lanes)
            srcs = [_read(w, slot, regs, inputs, const, read_lanes[slot]) for slot in range(1, n + 1)]
            for slot, v in enumerate(srcs, 1):
                for x in (v[i] for i in read_lanes[slot]):   # what the op reads, not what it writes
                    if prec == 1 and f16(x) != x and not math.isnan(x):   # NaN is a binary16 value
                        raise Unmodelled("fp16 instruction on a non-fp16 value %r" % x)
                    if prec == 2 and not (-2.0 <= x < 2.0 and x * 1024 == int(x * 1024)):
                        raise Unmodelled("fx12 instruction on a non-fx12 value %r" % x)
            while len(srcs) < 3:
                srcs.append([0.0] * 4)
            if stand_in is not None:
                res = [f32(stand_in(srcs[0][i], srcs[1][i], srcs[2][i])) if i in lanes else 0.0 for i in range(4)]
            else:
                res = ([f32(x) for x in texture((w[0] >> 17) & 0xF, srcs[0][0], srcs[0][1])] if is_tex
                       else extra[1](*srcs[:n]) if extra is not None else _op(opc, *srcs))
            if _scale != 1.0:
                res = [f32(x * _scale) for x in res]
            if (w[0] >> 31) & 1:
                res = [min(1.0, max(0.0, x)) for x in res]
            half = (w[0] >> 7) & 1
            if half or prec == 1:
                res = [f16(x) for x in res]
            # the test reads CC as it was BEFORE this instruction's own write
            commit = mask
            if cond != 7:
                commit = 0
                for i in range(4):
                    if mask & (1 << i):
                        v = cc[ccswz[i]]
                        if v is None:
                            raise UndefinedValue("CC.%s tested before it was written" % "xyzw"[ccswz[i]])
                        if _CC_TEST[cond](v):
                            commit |= 1 << i
            if cc_write:
                for i in range(4):
                    if commit & (1 << i):
                        if res[i] != res[i]:
                            raise Unmodelled("NaN written to CC.%s" % "xyzw"[i])
                        cc[i] = res[i]
            if not out_none:
                regs.write(('H' if half else 'R', (w[0] >> 1) & 0x3F), commit, res)
        if w[0] & 1:
            ended = True
            break
    if not ended:
        raise Unmodelled("no PROGRAM_END")
    prog = struct.unpack_from(">8I", blob, 0)[5]
    key = ('H', (0, 4, 6, 8)[color]) if blob[prog + 19] else ('R', (0, 2, 3, 4)[color])
    out = regs.read(output or key, list(out_lanes), output=True)
    return [out[i] for i in out_lanes]


# ---- self-test: encoded controls, no compiler needed -----------------------
def _src(kind, reg=0, swz=0xE4, half=0, neg=0):
    return kind | (reg << 2) | (half << 8) | (swz << 9) | (neg << 17)


def _ins(opc, dst, mask, srcs, half=0, end=0, out_none=0, sel=0):
    from fp_sources import TEMP as T
    s = list(srcs) + [_src(T)] * (3 - len(srcs))
    w0 = end | (dst << 1) | (half << 7) | (mask << 9) | (sel << 13) | (opc << 24) | (out_none << 30)
    return [w0, s[0] | (7 << 18), s[1], s[2]]


def _container(words, h0=0):
    from fp_sources import FP_PROFILE, FORMAT_REVISION
    swap = lambda v: ((v >> 16) | (v << 16)) & 0xffffffff
    ucode = b''.join(struct.pack('>I', swap(w)) for w in words)
    total = 64 + len(ucode)
    head = struct.pack('>8I', FP_PROFILE, FORMAT_REVISION, total, 0, 0, 32, len(ucode), 64)
    sub = bytearray(22)
    sub[19] = h0
    return head + bytes(sub) + bytes(64 - 32 - 22) + ucode


def _same(got, want):
    """Lane-wise equality where NaN equals NaN (a self-test expectation)."""
    return len(got) == len(want) and all(
        (math.isnan(g) and math.isnan(w)) or g == w for g, w in zip(got, want))


def self_test():
    T, I = TEMP, INPUT
    tex0 = 0x4
    a = [0.25, -0.5, 1.0, 1.5]
    rows = []
    # GREEN controls
    rows.append(('green: MOV R0, TEX0', _container(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0, end=1)), a))
    rows.append(('green: R1=TEX0; R0=R1+R1',
                 _container(_ins(MOV, 1, 0xF, [_src(I)], sel=tex0) + _ins(ADD, 0, 0xF, [_src(T, 1), _src(T, 1)], end=1)),
                 [2 * x for x in a]))
    rows.append(('green: R0 = RCP(TEX0.x) broadcast',
                 _container(_ins(RCP, 0, 0xF, [_src(I)], sel=tex0, end=1)), [4.0] * 4))
    rows.append(('green: H0 output (outputFromH0)', _container(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0, half=1, end=1), h0=1), a))
    # RED controls (review of fae9ca52): each must be refused, not evaluated
    rows.append(('red: MOV R0, R5 (undefined source)', _container(_ins(MOV, 0, 0xF, [_src(T, 5)], end=1)), None))
    rows.append(('red: R0=.., H0.x=.., R0.w=.. (stale xyz output)',
                 _container(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0) + _ins(MOV, 0, 0x1, [_src(I)], sel=tex0, half=1)
                            + _ins(MOV, 0, 0x8, [_src(I)], sel=tex0, end=1)), None))
    rows.append(('red: OUT_NONE only (output never written)',
                 _container(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0, out_none=1, end=1)), None))
    rows.append(('red: R0.xy written, output needs zw',
                 _container(_ins(MOV, 0, 0x3, [_src(I)], sel=tex0, end=1)), None))
    # condition codes: R0 = TEX1, CC = TEX0, R0(NE) = TEX0  ->  per-lane TEX0 != 0 ? TEX0 : TEX1
    def _pred(words, cond, swz=(0, 1, 2, 3)):
        words[1] = (words[1] & ~(0xFF << 18 | 7 << 18)) | (cond << 18)
        for i, c in enumerate(swz):
            words[1] |= c << (21 + 2 * i)
        return words
    tex1 = 0x5
    b = [1.25, 0.75, -1.0, 0.5]
    az = [0.25, 0.0, 1.0, 0.0]
    ccset = _ins(MOV, 63, 0xF, [_src(I)], sel=tex0, out_none=1)
    ccset[0] |= 1 << 8
    sel = lambda cond, swz=(0, 1, 2, 3): (_ins(MOV, 0, 0xF, [_src(I)], sel=tex1) + ccset
                                          + _pred(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0, end=1), cond, swz))
    rows.append(('green: per-lane select on CC (NE)', _container(sel(5)), [0.25, 0.75, 1.0, 0.5], az, b))
    rows.append(('green: per-lane select on CC (EQ)', _container(sel(2)), [1.25, 0.0, -1.0, 0.0], az, b))
    rows.append(('green: scalar select broadcast CC.x', _container(sel(5, (0, 0, 0, 0))), [0.25, 0.0, 1.0, 0.0], az, b))
    rows.append(('red: predicated MOV with CC never written',
                 _container(_ins(MOV, 0, 0xF, [_src(I)], sel=tex1)
                            + _pred(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0, end=1), 5)), None, az, b))
    # IF: CC = TEX0; R0 = TEX1; IF(cond CC.x) R0 = TEX0 [ELSE R0 = TEX0 + TEX0]; R0 = R0
    def _if(cond, els, end, lane=0):
        return [0x42400000, (cond << 18) | (lane * 0x55) << 21, 0x80000000 | els, end]
    mov1, mov0 = _ins(MOV, 0, 0xF, [_src(I)], sel=tex1), _ins(MOV, 0, 0xF, [_src(I)], sel=tex0)
    twice = _ins(ADD, 0, 0xF, [_src(I), _src(I)], sel=tex0); last = _ins(MOV, 0, 0xF, [_src(T, 0)], end=1)
    block = lambda cond, lane=0: _container(mov1 + ccset + _if(cond, 16, 16, lane) + mov0 + last)
    both = lambda cond, lane=0: _container(mov1 + ccset + _if(cond, 16, 20, lane) + mov0 + twice + last)
    rows.append(('green: IF taken', block(5), az, az, b))
    rows.append(('green: IF not taken', block(5, 1), b, az, b))
    rows.append(('green: IF/ELSE, first part', both(5), az, az, b))
    rows.append(('green: IF/ELSE, second part', both(5, 1), [2 * x for x in az], az, b))
    # the inner IF (at dword 12) ends where the ELSE part of the outer one starts
    nest = lambda lane, inner: _container(mov1 + ccset + _if(5, 20, 24, lane) + _if(5, 20, 20, inner) + mov0 + twice + last)
    rows.append(('green: nested IF, both taken', nest(0, 0), az, az, b))
    rows.append(('green: nested IF, inner not taken', nest(0, 1), b, az, b))
    rows.append(('green: nested IF, outer not taken', nest(1, 0), [2 * x for x in az], az, b))
    rows.append(('red: IF tests CC never written', _container(mov1 + _if(5, 12, 12) + mov0 + last), None, az, b))
    rows.append(('red: IF without an instruction at the end', _container(mov1 + ccset + _if(5, 20, 20) + mov0 + last), None, az, b))
    rows.append(('red: IF with ELSE behind the end', _container(mov1 + ccset + _if(5, 20, 16) + mov0 + twice + last), None, az, b))
    for name, outer in (('a part without ELSE', (5, 20, 20)), ('a part that runs when the test fails', (2, 12, 20))):
        rows.append(('red: inner IF ends behind ' + name,
                     _container(mov1 + ccset + _if(*outer) + _if(5, 20, 24) + mov0 + twice + last), None, az, b))
    rows.append(('red: inner IF ends behind the outer part',
                 _container(mov1 + ccset + _if(5, 20, 24) + _if(5, 24, 24) + mov0 + twice + last), None, az, b))
    # RCP precision is judged on the lane it READS (review): fx12/fp16
    # RCP R0.y, TEX0.x with TEX0.x = 0.1 must refuse; masked and swizzled
    # reads of representable lanes stay green
    def _rcp(dst_mask, swz, prec):
        words = _ins(RCP, 0, dst_mask, [_src(I, swz=swz)], sel=tex0, end=1)
        words[0] |= prec << 22
        return _container(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0) + words)
    tenth = [0.1, 0.5, 0.25, 1.0]
    rows.append(('red: fx12 RCP R0.y, TEX0.x (0.1 not fx12)', _rcp(0x2, 0x00, 2), None, tenth, b))
    rows.append(('red: fp16 RCP R0.y, TEX0.x (0.1 not fp16)', _rcp(0x2, 0x00, 1), None, tenth, b))
    rows.append(('green: fx12 RCP R0.y, TEX0.z (masked)', _rcp(0x2, 0xAA, 2), [0.1, 4.0, 0.25, 1.0], tenth, b))
    rows.append(('green: fp16 RCP R0.xw, TEX0.y (swizzled)', _rcp(0x9, 0x55, 1), [2.0, 0.5, 0.25, 2.0], tenth, b))
    rows.append(('green: fp32 RCP R0.y, TEX0.x', _rcp(0x2, 0x00, 0), [0.1, f32(1 / 0.1), 0.25, 1.0], tenth, b))
    # DIV: every lane of src0 over src1's x lane after swizzle
    def _div(swz1, prec=0, mask=0xF):
        words = _ins(DIV, 0, mask, [_src(I), _src(I, swz=swz1)], sel=tex0, end=1)
        words[0] |= prec << 22
        return _container(words)
    rows.append(('green: DIV R0, TEX0, TEX0.y (vector / scalar)', _div(0x55), [-0.5, 1.0, -2.0, -3.0]))
    # identity divisor swizzle: scalar src1.x gives a / a.x, a per-lane model would give 1s
    rows.append(('green: DIV R0, TEX0, TEX0 (divisor is lane x)', _div(0xE4), [1.0, -2.0, 4.0, 6.0]))
    rows.append(('green: DIV R0, TEX0, TEX0.w', _div(0xFF), [f32(x / 1.5) for x in a]))
    rows.append(('red: fx12 DIV, divisor TEX0.x = 0.1 not fx12', _div(0x00, prec=2), None, tenth, b))
    rows.append(('green: fx12 DIV R0, TEX0, TEX0.y (all fx12)', _div(0x55, prec=2), [-0.5, 1.0, -2.0, -3.0]))
    for scale, factor in ((1, 2.0), (6, 0.25), (4, None)):  # x2, /4, reserved (review)
        words = _ins(MOV, 0, 0xF, [_src(I)], sel=tex0, end=1)
        words[2] |= scale << 28
        rows.append(('%s: output scale encoding %d' % ('green' if factor else 'red', scale),
                     _container(words), [f32(x * factor) for x in a] if factor else None))
    # input selectors: TEXCOORD8/9 (0xC/0xD) and POSITION (0x0) read the
    # caller's input; a selector the caller does not supply, and FACING
    # (0xE), are refused
    for sel_, name_ in ((0xC, 'TEX8'), (0xD, 'TEX9'), (0x0, 'WPOS')):
        rows.append(('green: MOV R0, %s (selector %#x)' % (name_, sel_),
                     _container(_ins(MOV, 0, 0xF, [_src(I)], sel=sel_, end=1)), b, {'TEX0': a, name_: b}))
        rows.append(('red: %s selector, input not supplied' % name_,
                     _container(_ins(MOV, 0, 0xF, [_src(I)], sel=sel_, end=1)), None, {'TEX0': a}))
    rows.append(('red: FACING selector 0xe stays unmodelled',
                 _container(_ins(MOV, 0, 0xF, [_src(I)], sel=0xE, end=1)), None, {'TEX0': a, 'FACING': b}))
    # FLR/FRC of a non-finite source: refused with a reason (math.floor raised
    # ValueError/OverflowError here, aborting a whole census, t_ef23a185); a
    # finite source still evaluates, and a non-finite value in a lane the
    # write mask leaves unread does not refuse
    for opn, opc in (('FLR', FLR), ('FRC', FRC)):
        for label, v in (('NaN', math.nan), ('+Inf', math.inf), ('-Inf', -math.inf)):
            rows.append(('red: %s R0, TEX0 with TEX0.y = %s' % (opn, label),
                         _container(_ins(opc, 0, 0xF, [_src(I)], sel=tex0, end=1)), None, {'TEX0': [1.5, v, 0.25, -2.75]}))
    rows.append(('green: FLR R0, TEX0 (finite)', _container(_ins(FLR, 0, 0xF, [_src(I)], sel=tex0, end=1)),
                 [1.0, -3.0, 0.0, -1.0], {'TEX0': [1.5, -2.25, 0.25, -0.5]}))
    rows.append(('green: FRC R0, TEX0 (finite)', _container(_ins(FRC, 0, 0xF, [_src(I)], sel=tex0, end=1)),
                 [0.5, 0.75, 0.25, 0.5], {'TEX0': [1.5, -2.25, 0.25, -0.5]}))
    rows.append(('green: FLR R0.x, TEX0 with a NaN only in an unread lane',
                 _container(_ins(MOV, 0, 0xF, [_src(I)], sel=0x5) + _ins(FLR, 0, 0x1, [_src(I)], sel=tex0, end=1)),
                 [1.0, 0.5, 0.75, -1.25], {'TEX0': [1.5, math.nan, math.inf, -math.inf], 'TEX1': [9.0, 0.5, 0.75, -1.25]}))
    # MIN/MAX of a NaN refuse, whichever operand holds it (Python's min/max
    # would answer by operand order); IEEE DIV by a signed zero keeps a NaN
    # numerator NaN and gives the infinity of the right sign otherwise.
    for opn, opc in (('MIN', MIN), ('MAX', MAX)):
        for pos, ins_ in (('first', {'TEX0': [1.0, math.nan, 0.5, 2.0], 'TEX1': [0.5, 1.0, 0.25, 3.0]}),
                          ('second', {'TEX0': [1.0, 1.0, 0.5, 2.0], 'TEX1': [0.5, math.nan, 0.25, 3.0]})):
            # one input register per instruction: R1 = TEX1, then op(TEX0, R1)
            rows.append(('red: %s R0, TEX0, R1(=TEX1), NaN in the %s operand' % (opn, pos),
                         _container(_ins(MOV, 1, 0xF, [_src(I)], sel=0x5)
                                    + _ins(opc, 0, 0xF, [_src(I), _src(T, 1)], sel=tex0, end=1)), None, ins_))
    # a NaN only in a lane the write mask leaves unread does not refuse
    # (unread lanes are not read: _read gives them 0.0)
    rows.append(('green: MIN R0.x, TEX0, R1 with NaNs only in unread lanes',
                 _container(_ins(MOV, 1, 0xF, [_src(I)], sel=0x5) + _ins(MOV, 0, 0xE, [_src(I)], sel=tex0)
                            + _ins(MIN, 0, 0x1, [_src(I), _src(T, 1)], sel=tex0, end=1)),
                 [0.5, 2.0, 3.0, 4.0], {'TEX0': [1.0, 2.0, 3.0, 4.0], 'TEX1': [0.5, math.nan, math.nan, math.nan]}))
    rows.append(('green: DIV R0, TEX0, TEX0.y with TEX0.y = +0 (NaN numerator stays NaN)', _div(0x55),
                 [math.nan, math.nan, math.inf, -math.inf], {'TEX0': [math.nan, 0.0, 1.0, -1.0]}))
    rows.append(('green: DIV R0, TEX0, TEX0.y with TEX0.y = -0', _div(0x55),
                 [math.nan, math.nan, -math.inf, math.inf], {'TEX0': [math.nan, -0.0, 1.0, -1.0]}))
    fails = 0
    for row in rows:
        name, blob, want = row[:3]
        if len(row) > 3 and isinstance(row[3], dict):
            ins = row[3]
        else:
            ins = {'TEX0': row[3], 'TEX1': row[4]} if len(row) > 3 else {'TEX0': a}
        try:
            got = evaluate(blob, ins)
            ok = want is not None and _same(got, want)
            detail = 'got %s' % got
        except Unmodelled as e:
            ok = want is None
            detail = 'refused: %s' % e
        fails += not ok
        print('  %-50s %s  (%s)' % (name, 'ok' if ok else 'FAIL', detail))
    # A stand-in is called per written lane with that lane's operands: a write
    # to w gets TEX0.w, not lane x; without the stand-in the opcode is refused.
    lg2 = _container(_ins(MOV, 0, 0xF, [_src(I)], sel=0x5) + _ins(0x1D, 0, 0x8, [_src(I)], sel=tex0, end=1))
    ins = {'TEX0': [64.0, 32.0, 16.0, 3.0], 'TEX1': [0.5, 0.25, 0.125, 9.0]}
    seen = []
    got = evaluate(lg2, ins, lane_ops={0x1D: lambda x, y, z: seen.append((x, y, z)) or x * 2.0})
    ok = _same(got, [0.5, 0.25, 0.125, 6.0]) and seen == [(3.0, 0.0, 0.0)]
    fails += not ok
    print('  %-50s %s  (got %s, calls %s)' % ('green: stand-in for a write to w gets lane w only', 'ok' if ok else 'FAIL', got, seen))
    try:
        evaluate(lg2, ins)
        ok = False
    except Unmodelled:
        ok = True
    fails += not ok
    print('  %-50s %s' % ('red: the same opcode without a stand-in', 'ok' if ok else 'FAIL'))
    kil = _container(_ins(MOV, 0, 0xF, [_src(I)], sel=tex0) + _ins(0x12, 0, 0xF, [_src(I)], sel=tex0, end=1))
    try:
        evaluate(kil, ins, lane_ops={0x12: lambda x, y, z: x})
        ok = False
    except Unmodelled:
        ok = True
    fails += not ok
    print('  %-50s %s' % ('red: a stand-in for KIL', 'ok' if ok else 'FAIL'))
    print('fp_eval self-test: %s' % ('PASS' if not fails else 'FAIL (%d)' % fails))
    return fails == 0


if __name__ == '__main__':
    import sys
    sys.exit(0 if self_test() else 1)
