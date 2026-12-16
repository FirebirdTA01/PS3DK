"""VP pow() of a VECTOR base must compute every lane from its own base lane.

A vertex program forced the base to .xxxx, so pow(u, 2.5) wrote pow(u.x, 2.5)
into every lane of the result (vp-pow-vector-lanes).  Checking the instruction shape
would not catch that - the lane-x program is well formed - so this EXECUTES the
compiled container: a small NV40 vertex decoder runs the vector unit
(MOV/MUL/ADD/MAD/MAX) and the scalar unit (MOV/RCP/RSQ/LG2/EX2), co-issued
pairs included, with the uniforms set to distinct per-lane values, and compares
COLOR0 against pow() computed here.  Anything the decoder does not model -
saturation, predication, condition-code updates, indexed inputs, a missing or
early END - is REFUSED, never ignored.
Helper-return checks explicitly opt into bank-0 vector condition-code updates
and predicates; the default pow checks retain their strict instruction subset.
Indexed-array checks opt into ARL plus address-register-relative constants;
undefined address lanes and out-of-range constant addresses are refused.

The table follows the established compiler (measured 2026-09-25): 2 and 3 are multiplies,
-1 / -0.5 / 0.5 use RCP / RSQ per lane, anything else is LG2 / MUL / EX2 per
lane.  Only VALUES are asserted, so a different but correct schedule passes.
Negative controls run through the same decoder and judge: every case's own
container, with each scalar-unit source swizzle forced to .xxxx (the defect's
shape), must be judged wrong.

usage: vp_pow_vector_check.py <rsx-cg-compiler> [--reference-dir DIR]
  --reference-dir: also judge <case>.vpo files found there (the established compiler output of
  the same sources, e.g. from --write-sources) - a check of the decoder itself.
  --write-sources DIR: write the case sources to DIR and exit.
"""
import math
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

BASE = (0.5, 2.0, 3.0, 10.0)
HEADER = 'void main(float4 p : POSITION, uniform float4 u, %s out float4 op : POSITION, out float4 c : COLOR0) {\n  op = p;\n  c = %s;\n}\n'
# name -> (extra uniform declarations, expression, extra uniform values, expected)
CASES = {}
for e in ['2.5', '2', '3', '-1', '0.5', '-0.5', '1.5']:
    CASES['lit' + e] = ('', 'pow(u, %s)' % e, {}, [b ** float(e) for b in BASE])
CASES['uscalar'] = ('uniform float e,', 'pow(u, e)', {'e': [2.5] * 4},
                    [b ** 2.5 for b in BASE])
EV = (2.5, 1.5, 0.5, 3.0)
CASES['uvector'] = ('uniform float4 e,', 'pow(u, e)', {'e': list(EV)},
                    [b ** x for b, x in zip(BASE, EV)])
CASES['swizzled'] = ('', 'pow(u.wzyx, 2.5)', {},
                     [b ** 2.5 for b in reversed(BASE)])

SAT, COND_TEST, COND_UPDATE, INDEX_INPUT = 1 << 26, 1 << 13, (1 << 14) | (1 << 29), 1 << 27
SRC_ABS = (1 << 21, 1 << 22, 1 << 23)   # word 0: |src0|, |src1|, |src2|
INDEX_CONST = 1 << 1                    # word 3: address-register-relative constant
COL0 = 1


class UndefinedValue(AssertionError):
    """A value consumed by a supported instruction has never been written."""


def require_defined(values, message):
    if any(value is None for value in values):
        raise UndefinedValue(message)


def evaluate(blob, uniforms, inputs=None, binary32=False, predication=False,
             indexed_constants=False, branches=False, max_steps=100000,
             saturation=False):
    """Run a VP container; ARL and relative constants require an explicit opt-in."""
    u = lambda off: struct.unpack_from('>I', blob, off)[0]
    assert len(blob) >= 32 and u(0) == 7003, 'not a VP container'
    size, off = u(24), u(28)
    assert size and size % 16 == 0 and off + size <= len(blob), 'invalid VP ucode'
    consts = {}
    for base in range(u(16), u(16) + 48 * u(12), 48):
        if u(base + 4) != 2178:          # uniform parameter records
            continue
        if u(base + 20):                 # compiled-in constant block
            consts[u(base + 12)] = list(struct.unpack_from('>4f', blob, u(base + 20)))
        nameoff = u(base + 16)
        name = blob[nameoff:blob.index(b'\0', nameoff)].decode() if nameoff else ''
        if name in uniforms:
            consts[u(base + 12)] = list(uniforms[name])
    regs, outputs = {}, {}
    addresses = [[None]*4 for _ in range(2)]
    cc = [None] * 4
    inputs = {0: [0.0, 0.0, 0.0, 1.0]} if inputs is None else inputs
    count = size // 16
    # A program counter, for BRA (opt-in).  The target is an instruction
    # index, IADDRH (word 2 bits 0..5) << 3 | IADDRL (word 3 bits 29..31);
    # the condition reads one replicated CC lane BEFORE this instruction's
    # writes; a co-issued vector op executes.  Running past max_steps is an
    # error, never a verdict.
    pc, steps = 0, 0
    while pc < count:
        steps += 1
        assert steps <= max_steps, 'more than %d instructions executed' % max_steps
        n = pc
        pc += 1
        w = struct.unpack_from('>4I', blob, off + 16 * n)
        for bit, what in ((SAT, 'saturation'), (COND_TEST, 'predication'),
                          (COND_UPDATE, 'condition-code update'), (INDEX_INPUT, 'indexed input')):
            if saturation and bit == SAT:
                continue
            if predication and bit in (COND_TEST, COND_UPDATE):
                continue
            assert not (w[0] & bit), 'unsupported control in instruction %d: %s' % (n, what)
        assert indexed_constants or not (w[3] & INDEX_CONST), 'unsupported control in instruction %d: indexed constant' % n
        assert bool(w[3] & 1) == (n == count - 1), 'END flag not on exactly the last instruction'
        vop, sop = (w[1] >> 22) & 31, (w[1] >> 27) & 31
        branch_to = None
        if sop == 9:
            assert branches, 'unsupported scalar opcode BRA (opt-in required)'
            assert not w[0] & (COND_TEST | COND_UPDATE | (1 << 25)), 'unsupported BRA control'
            assert vop != 4, 'BRA co-issued with a three-source op'
            assert not w[3] & 1, 'BRA carries the END flag'
            mode = (w[0] >> 10) & 7
            target = ((w[2] & 63) << 3) | (w[3] >> 29)
            assert target < count, 'BRA target outside the program'
            if mode in (0, 7):
                # TR / FL do not read the condition (the established compiler writes an
                # unconditional BRA TR with an xyzw swizzle).
                relation = 7
            else:
                swz = [(w[0] >> (8 - 2 * j)) & 3 for j in range(4)]
                assert len(set(swz)) == 1, 'BRA on a non-replicated condition swizzle'
                value = cc[swz[0]]
                require_defined([value], 'BRA reads undefined/nonfinite CC')
                assert math.isfinite(value), 'BRA reads undefined/nonfinite CC'
                relation = 1 if value < 0 else 2 if value == 0 else 4
            if mode & relation:
                branch_to = target
            sop = 0   # the scalar slot was the branch
        enabled = [True] * 4
        if predication and w[0] & (COND_TEST | COND_UPDATE):
            assert not w[0] & (1 << 25), 'condition bank 1 is not modeled'
            assert not (w[0] & COND_UPDATE) or (vop and not sop), 'co-issued/scalar CC update is not modeled'
            if w[0] & COND_TEST:
                mode = (w[0] >> 10) & 7
                # A masked-off lane does not consume its condition code.
                # Reference programs commonly initialize only CC.x before
                # a predicated scalar-lane write with identity CC swizzles.
                active_mask = (((w[3] >> 13) & 15) if vop else 0) | (((w[3] >> 17) & 15) if sop else 0)
                for lane in range(4):
                    if not active_mask & (8 >> lane):
                        continue
                    value = cc[(w[0] >> (8-2*lane)) & 3]
                    require_defined([value], 'predicate reads undefined/nonfinite CC')
                    assert math.isfinite(value), 'predicate reads undefined/nonfinite CC'
                    relation = 1 if value < 0 else 2 if value == 0 else 4
                    enabled[lane] = bool(mode & relation)
        fields = [((w[1] & 255) << 9) | (w[2] >> 23), (w[2] >> 6) & 0x1ffff,
                  ((w[2] & 63) << 11) | (w[3] >> 21)]

        def source(field, which):
            kind, reg = field & 3, (field >> 2) & 63
            assert kind in (1, 2, 3), 'unsupported source kind'
            constant = (w[1] >> 12) & 511
            if kind == 3 and w[3] & INDEX_CONST:
                address = addresses[(w[0] >> 24) & 1][w[0] & 3]
                require_defined([address], 'relative constant reads undefined address')
                constant += address
                assert 0 <= constant < 512, 'constant address out of range'
            values = (regs.get(reg, [None] * 4) if kind == 1
                      else inputs.get((w[1] >> 8) & 15, [None] * 4) if kind == 2
                      else consts.get(constant, [None] * 4))
            sign = -1.0 if field & 0x10000 else 1.0
            absolute = bool(w[0] & SRC_ABS[which])   # |x| first, then negate
            picked = [values[(field >> (14 - 2 * j)) & 3] for j in range(4)]
            return [None if x is None else sign * (abs(x) if absolute else x) for x in picked]

        writes = []
        address_writes = []
        if vop:
            if vop == 13:
                assert indexed_constants, 'unsupported vector opcode ARL (opt-in required)'
                assert not w[0] & (COND_TEST | COND_UPDATE | (1 << 30)), 'unsupported ARL control'
                assert ((w[0] >> 15) & 63) < 2, 'invalid ARL destination'
            # Decode only consumed source slots. Unused slots may contain
            # arbitrary fields, including a relative source before the ARL.
            sources = {1: (0,), 2: (0, 1), 3: (0, 2), 4: (0, 1, 2),
                       5: (0, 1), 6: (0, 1), 7: (0, 1), 9: (0, 1), 10: (0, 1),
                       11: (0, 1), 12: (0, 1), 13: (0,), 14: (0,),
                       15: (0,), 16: (0, 1), 18: (0, 1), 19: (0, 1), 20: (0, 1), 22: (0,)}
            assert vop in sources, 'unsupported vector opcode %d' % vop
            a, b, c = [source(fields[k], k) if k in sources[vop] else [None]*4 for k in range(3)]
            mask = (w[3] >> 13) & 15
            lanes = [j for j in range(4) if mask & (8 >> j) and enabled[j]]
            res = [None] * 4
            for j in lanes:
                args = (a[j], b[j], c[j])
                if vop == 1:
                    res[j] = a[j]
                elif vop == 13:
                    require_defined([a[j]], 'undefined/nonfinite ARL source')
                    assert math.isfinite(a[j]), 'undefined/nonfinite ARL source'
                    res[j] = math.floor(a[j])
                elif vop in (5, 7):  # VP DP3 / DP4 (FP DP4 has a different opcode)
                    width = 3 if vop == 5 else 4
                    require_defined(a[:width] + b[:width], 'dot reads an undefined lane')
                    res[j] = sum(a[k] * b[k] for k in range(width))
                elif vop == 6:  # DPH: a.xyz . b.xyz + b.w, the first operand's w is not read
                    require_defined(a[:3] + b, 'DPH reads an undefined lane')
                    res[j] = sum(a[k] * b[k] for k in range(3)) + b[3]
                elif vop == 22:  # SSG: the sign of the lane
                    require_defined([a[j]], 'vector op reads an undefined lane')
                    res[j] = float((a[j] > 0) - (a[j] < 0))
                elif vop in (2, 3, 4, 9, 10, 11, 12, 14, 15, 16, 18, 19, 20):
                    # opcode numbers from nvfx_shader.h NVFX_VP_INST_VEC_OP_*:
                    # MIN 0x09, SLT 0x0B, FRC 0x0E, FLR 0x0F, SNE 0x14
                    need = {2: (0, 1), 3: (0, 2), 4: (0, 1, 2), 9: (0, 1), 10: (0, 1),
                            11: (0, 1), 12: (0, 1), 14: (0,), 15: (0,), 16: (0, 1), 18: (0, 1),
                            19: (0, 1), 20: (0, 1)}[vop]
                    require_defined([args[k] for k in need], 'vector op reads an undefined lane')
                    res[j] = {2: lambda: a[j] * b[j], 3: lambda: a[j] + c[j],
                              4: lambda: a[j] * b[j] + c[j], 9: lambda: min(a[j], b[j]),
                              10: lambda: max(a[j], b[j]),
                              11: lambda: float(a[j] < b[j]),
                              12: lambda: float(a[j] >= b[j]),
                              14: lambda: a[j] - math.floor(a[j]),
                              15: lambda: float(math.floor(a[j])),
                              16: lambda: float(a[j] == b[j]),
                              18: lambda: float(a[j] > b[j]),
                              19: lambda: float(a[j] <= b[j]),
                              20: lambda: float(a[j] != b[j])}[vop]()
                else:
                    raise AssertionError('unsupported vector opcode %d' % vop)
            out = bool(w[0] & (1 << 30))
            dst = (w[3] >> 2) & 31 if out else (w[0] >> 15) & 63
            if vop == 13:
                address_writes.append((dst, lanes, res))
            else:
                writes.append((out, dst, lanes, res))
        if sop:
            x = source(fields[2], 2)[0]
            require_defined([x], 'scalar op reads an undefined lane')
            # IEEE at zero (a loop may divide by its -0.0 induction):
            # RCP(+-0) = +-inf, RSQ(0) = +inf, LG2(0) = -inf.
            v = {1: lambda t: t,
                 2: lambda t: 1.0 / t if t != 0 else math.copysign(math.inf, t),
                 4: lambda t: 1.0 / math.sqrt(abs(t)) if t != 0 else math.inf,
                 13: lambda t: math.log2(abs(t)) if t != 0 else -math.inf,
                 14: lambda t: 2.0 ** t}.get(sop)
            assert v, 'unsupported scalar opcode %d' % sop
            mask = (w[3] >> 17) & 15
            lanes = [j for j in range(4) if mask & (8 >> j) and enabled[j]]
            # Word3 bits7..12 form ONE six-bit temp index. Bit12 is not
            # a separate result flag: treating it as one loses R32..R47.
            # The vector-result bit chooses which slot owns the shared output.
            temp = (w[3] >> 7) & 63
            output = (w[3] >> 2) & 31
            values = [v(x)] * 4
            if temp != 63:
                writes.append((False, temp, lanes, values))
            if not w[0] & (1 << 30) and output != 31:
                writes.append((True, output, lanes, values))
        # Co-issued sources see the address state from before this instruction.
        for dst, lanes, res in address_writes:
            for j in lanes:
                addresses[dst][j] = res[j]
        for out, dst, lanes, res in writes:
            target = (outputs if out else regs).setdefault(dst, [None] * 4)
            for j in lanes:
                # Opt-in for rounding-sensitive probes. Legacy transcendental
                # tests retain their wider host model. MAD rounds once here;
                # separate MUL/ADD instructions each round at their own write.
                value = (struct.unpack('>f', struct.pack('>f', res[j]))[0]
                         if binary32 and res[j] is not None else res[j])
                if saturation and w[0] & SAT and value is not None:
                    # Comparison-based clamp preserves NaN, as specified by
                    # NV_vertex_program3 destination update. Opt-in only.
                    value = 0.0 if value < 0.0 else 1.0 if value > 1.0 else value
                if predication and w[0] & COND_UPDATE:
                    cc[j] = value
                if out or dst != 63:  # vector destination sentinel: CC-only write
                    target[j] = value
        if branch_to is not None:
            pc = branch_to
    return outputs


def predication_selftest():
    """Independent MOV-only instrument controls, without invoking a compiler."""
    def mov(*, output=False, update=False, test=False, negate=False, mask=15):
        # Input register 0, identity source swizzle; output 0 or CC-only.
        src = 2 | (1 << 12) | (2 << 10) | (3 << 8) | (0x10000 if negate else 0)
        w0 = (63 << 15) | ((5 if test else 7) << 10)
        if output:
            w0 |= 1 << 30
        if update:
            w0 |= COND_UPDATE
        if test:
            w0 |= COND_TEST  # all predicate lanes read CC.x
        return [w0, (1 << 22) | (src >> 9), (src & 511) << 23, (mask << 13) | (31 << 7)]

    words = [mov(output=True), mov(update=True, mask=8), mov(output=True, test=True, negate=True)]
    words[-1][3] |= 1

    def container(instructions):
        code = b''.join(struct.pack('>4I', *w) for w in instructions)
        return struct.pack('>8I', 7003, 6, 80 + len(code), 0, 32, 32, len(code), 80) + bytes(48) + code

    for x in (-0.25, 0.0, 0.25):
        value = [x, 0.5, -1.0, 2.0]
        want = [-v for v in value] if x else value
        assert evaluate(container(words), {}, {0: value}, predication=True)[0] == want

    missing_cc = [w.copy() for w in words]
    missing_cc[1][0] &= ~COND_UPDATE
    try:
        evaluate(container(missing_cc), {}, {0: [1.0] * 4}, predication=True)
    except AssertionError as error:
        assert 'undefined/nonfinite CC' in str(error)
    else:
        raise AssertionError('VP instrument accepted an uninitialized predicate')

    reversed_cc = [w.copy() for w in words]
    reversed_cc[2][0] = (reversed_cc[2][0] & ~(7 << 10)) | (2 << 10)  # EQ instead of NE
    assert evaluate(container(reversed_cc), {}, {0: [1.0] * 4}, predication=True)[0] == [1.0] * 4
    # Independently encode SLE input.xyzw, input.wwww: cover less/equal/
    # greater and make an SGT opcode mutant observably disagree.
    sle = mov(output=True)
    sle[1] = (sle[1] & ~(31 << 22)) | (19 << 22)
    rhs = 2 | sum(3 << (14-2*j) for j in range(4))
    sle[2] = (sle[2] & ~(0x1ffff << 6)) | (rhs << 6)
    sle[3] |= 1
    value = [0.25, 0.5, 0.75, 0.5]
    assert evaluate(container([sle]), {}, {0: value})[0] == [1, 1, 0, 1]
    sle[1] = (sle[1] & ~(31 << 22)) | (18 << 22)
    assert evaluate(container([sle]), {}, {0: value})[0] == [0, 0, 1, 0]
    sle[1] = (sle[1] & ~(31 << 22)) | (16 << 22)
    assert evaluate(container([sle]), {}, {0: value})[0] == [0, 1, 0, 1]
    print('VP instrument: predication and SLE/SEQ boundary controls PASS')


def indexed_constants_selftest():
    """Independent encoded ARL/relative MOV controls; no compiler required."""
    def instruction(op, *, bank=0, mask=8, output=False, relative=False,
                    lane=0, base=100, const=False):
        src = (3 if const else 2) | (1 << 12) | (2 << 10) | (3 << 8)
        w0 = (bank << 15) | (7 << 10)
        if output:
            w0 |= 1 << 30
        if relative:
            w0 |= (bank << 24) | lane
        return [w0, (op << 22) | (base << 12) | (src >> 9),
                (src & 511) << 23, (mask << 13) | (31 << 7) | (2 if relative else 0)]

    def container(words):
        # Three explicitly initialized, distinct registers c[100..102].
        record_start, defaults = 80, 80 + 3*48
        code_start = defaults + 3*16
        words = [w.copy() for w in words]
        words[-1][3] |= 1
        code = b''.join(struct.pack('>4I', *w) for w in words)
        records = b''.join(struct.pack('>12I', 1048, 2178, 0x1006, 100+i,
                                      0, defaults+i*16, 0, 0, 0, 0xffffffff, 1, 0)
                           for i in range(3))
        values = b''.join(struct.pack('>4f', *[10*i+j+1 for j in range(4)]) for i in range(3))
        return (struct.pack('>8I', 7003, 6, code_start+len(code), 3,
                            record_start, 32, len(code), code_start)
                + bytes(48) + records + values + code)

    def run(words, value, **kwargs):
        return evaluate(container(words), {}, {0: value}, **kwargs)

    def refused(words, value, message, **kwargs):
        try:
            run(words, value, **kwargs)
        except AssertionError as error:
            assert message in str(error), str(error)
        else:
            raise AssertionError('indexed-constant instrument accepted ' + message)

    arl = instruction(13)
    read = instruction(1, output=True, mask=15, relative=True, const=True)
    # The feature is opt-in, including ARL in a program with no relative read.
    refused([arl, read], [1, 0, 0, 0], 'ARL')
    refused([read], [1, 0, 0, 0], 'indexed constant')
    for bank in (0, 1):
        for lane in range(4):
            a = instruction(13, bank=bank, mask=8 >> lane)
            r = instruction(1, bank=bank, lane=lane, output=True,
                            mask=15, relative=True, const=True)
            for index in (0, 1.75, 2):
                value = [999]*4
                value[lane] = index
                want = [10*math.floor(index)+j+1 for j in range(4)]
                assert run([a, r], value, indexed_constants=True)[0] == want
    # Negative fractions floor towards -infinity, not towards zero.
    shifted = instruction(1, output=True, mask=15, relative=True, const=True, base=101)
    assert run([arl, shifted], [-0.25, 0, 0, 0], indexed_constants=True)[0] == [1, 2, 3, 4]
    # Wrong base is judged wrong, not silently corrected to the allocated block.
    assert run([arl, shifted], [0, 0, 0, 0], indexed_constants=True)[0] != [1, 2, 3, 4]
    refused([read], [0]*4, 'undefined address', indexed_constants=True)
    wrong_lane = instruction(1, lane=1, output=True, mask=15, relative=True, const=True)
    refused([arl, wrong_lane], [0]*4, 'undefined address', indexed_constants=True)
    wrong_bank = instruction(1, bank=1, output=True, mask=15, relative=True, const=True)
    refused([arl, wrong_bank], [0]*4, 'undefined address', indexed_constants=True)
    for index in (-101, 412):
        refused([arl, read], [index, 0, 0, 0], 'constant address out of range', indexed_constants=True)
    for value in (float('nan'), float('inf'), -float('inf')):
        refused([arl, read], [value, 0, 0, 0], 'nonfinite ARL', indexed_constants=True)
    # A masked ARL keeps the other address lanes, independently of R0.
    arl_y = instruction(13, mask=4)
    assert run([arl, arl_y, read], [1, 2, 0, 0], indexed_constants=True)[0] == [11, 12, 13, 14]
    bad_dst = instruction(13, bank=2)
    refused([bad_dst, read], [0]*4, 'ARL destination', indexed_constants=True)
    # Co-issued scalar MOV reads the OLD A0.x while ARL writes the new one.
    coissued = instruction(13)
    coissued[1] |= 1 << 27  # scalar MOV
    scalar_src = 3  # c[100].xxxx
    coissued[2] |= scalar_src >> 11
    coissued[3] |= ((scalar_src & 2047) << 21) | (8 << 17) | (1 << 12) | INDEX_CONST
    # Prime A0.x from input.y (2), then update it from input.x (1).
    prime = arl.copy()
    prime_src = 2 | sum(1 << (14-2*j) for j in range(4))
    prime[1] = (prime[1] & ~255) | (prime_src >> 9)
    prime[2] = (prime_src & 511) << 23
    assert run([prime, coissued], [1, 2, 0, 0], indexed_constants=True)[0][0] == 21
    refused([coissued], [1, 2, 0, 0], 'undefined address', indexed_constants=True)
    # A later ARL must replace the prior address, rather than cache it forever.
    assert run([prime, arl, read], [1, 2, 0, 0], indexed_constants=True)[0] == [11, 12, 13, 14]
    # An unused source must not read a relative constant / an uninitialized A0.
    input_mov = instruction(1, output=True, mask=15, relative=True)
    assert run([input_mov], [1, 2, 3, 4], indexed_constants=True)[0] == [1, 2, 3, 4]
    # Preserve old strictness outside this opt-in: indexed input is not ARL.
    input_mov[0] |= INDEX_INPUT
    refused([input_mov], [0]*4, 'indexed input', indexed_constants=True)
    print('VP instrument: indexed-constant controls PASS')


def scalar_sources_to_x(blob):
    """The defect's shape: every scalar-unit source reads lane x."""
    u = lambda off: struct.unpack_from('>I', blob, off)[0]
    size, off = u(24), u(28)
    out, changed = bytearray(blob), 0
    for pos in range(off, off + size, 16):
        w = list(struct.unpack_from('>4I', out, pos))
        if (w[1] >> 27) & 31:
            # source-2 swizzle = field bits 14..7: bits 11..14 are w[2] bits 0..3,
            # bits 7..10 are w[3] bits 28..31.
            new2, new3 = w[2] & ~0xF, w[3] & ~(0xF << 28)
            changed += (new2, new3) != (w[2], w[3])
            w[2], w[3] = new2, new3
            struct.pack_into('>4I', out, pos, *w)
    return bytes(out), changed


def word_mutant(blob, pick, edit):
    """Rewrite instruction words: edit(index, count, [w0..w3]) for instructions pick() selects."""
    u = lambda off: struct.unpack_from('>I', blob, off)[0]
    size, off = u(24), u(28)
    out, count = bytearray(blob), size // 16
    for n, pos in enumerate(range(off, off + size, 16)):
        w = list(struct.unpack_from('>4I', out, pos))
        if pick(n, count, w):
            edit(n, count, w)
            struct.pack_into('>4I', out, pos, *w)
    return bytes(out)


def established_controls(blob, name):
    """The judge itself must reject each of these; returns a list of failures."""
    first, last = (lambda n, c, w: n == 0), (lambda n, c, w: n == c - 1)
    def set_sat(n, c, w): w[0] |= SAT
    def early_end(n, c, w): w[3] |= 1
    def lose_end(n, c, w): w[3] &= ~1
    def col0_writer(n, c, w):
        vec = bool(w[0] & (1 << 30)) and (w[3] >> 2) & 31 == COL0
        sca = bool(w[3] & (1 << 12)) and (w[3] >> 2) & 31 == COL0
        return vec or sca
    def redirect(n, c, w): w[3] = (w[3] & ~(31 << 2)) | (2 << 2)   # COLOR0 -> output 2
    controls = {
        'saturation': word_mutant(blob, first, set_sat),
        'early END': word_mutant(blob, first, early_end),
        'missing END': word_mutant(blob, last, lose_end),
        'COLOR0 redirected': word_mutant(blob, col0_writer, redirect),
    }
    failures = []
    for what, mutant in controls.items():
        if mutant == blob:
            failures.append('%s control changed nothing' % what)
        elif judge(mutant, name)[0]:
            failures.append('%s was accepted' % what)
    nan = dict(CASES[name][2], u=[float('nan')] + list(BASE[1:]))
    if judge(blob, name, nan)[0]:
        failures.append('a NaN lane was accepted')
    return failures


def judge(blob, name, uniforms=None):
    extra = CASES[name][2]
    uniforms = uniforms or dict({'u': BASE}, **extra)
    try:
        got = evaluate(blob, uniforms).get(COL0)
    except AssertionError as err:
        return False, 'decoder refused: %s' % err
    want = CASES[name][3]
    if got is None:
        return False, 'no COLOR0 output'
    bad = [j for j in range(4) if got[j] is None or not math.isfinite(got[j]) or
           abs(got[j] - want[j]) > 1e-4 * max(1.0, abs(want[j]))]
    shown = [None if g is None else round(g, 5) for g in got]
    return not bad, '%s want %s%s' % (shown, [round(x, 5) for x in want],
                                      '' if not bad else '  WRONG lanes %s' % bad)


def branches_selftest():
    """Independent encoded BRA controls; no compiler required."""
    ident = (1 << 12) | (2 << 10) | (3 << 8)

    def mov(inp, *, out=None, cc=False):
        # MOV from input register `inp` (identity swizzle) to o[out], or a
        # CC-only write of lane x (COND_UPDATE, vector destination 63).
        src = 2 | ident
        w0 = (63 << 15) | (7 << 10)
        if out is not None:
            w0 |= 1 << 30
        if cc:
            w0 |= COND_UPDATE
        mask = 8 if cc else 15
        w3 = (mask << 13) | (31 << 7) | ((out or 0) << 2 if out is not None else 31 << 2)
        return [w0, (1 << 22) | (inp << 8) | (src >> 9), (src & 511) << 23, w3]

    def bra(cond, target, lanes=(0, 0, 0, 0)):
        swz = sum(l << (8 - 2 * j) for j, l in enumerate(lanes))
        return [0x001f8000 | (cond << 10) | swz, 0x4800000d,
                0x8106c080 | (target >> 3), 0x00401ffc | ((target & 7) << 29)]

    def container(words):
        words = [w.copy() for w in words]
        words[-1][3] |= 1
        code = b''.join(struct.pack('>4I', *w) for w in words)
        start = 80
        return struct.pack('>8I', 7003, 6, start + len(code), 0, start, 32, len(code), start) + bytes(48) + code

    def run(words, ins, **kw):
        return evaluate(container(words), {}, ins, predication=True, **kw)

    def refused(words, ins, message, **kw):
        try:
            run(words, ins, **kw)
        except AssertionError as error:
            assert message in str(error), str(error)
        else:
            raise AssertionError('branch instrument accepted ' + message)

    EQ, NE, TR = 2, 5, 7
    # 0: CC.x <- v0.x; 1: BRA EQ -> 3; 2: o[1] <- v1; 3: o[0] <- v2 (END)
    prog = [mov(0, cc=True), bra(EQ, 3), mov(1, out=1), mov(2, out=0)]
    ins = lambda x: {0: [x, 0, 0, 0], 1: [5, 6, 7, 8], 2: [1, 2, 3, 4]}
    assert run(prog, ins(0.0), branches=True) == {0: [1, 2, 3, 4]}, 'EQ taken'
    assert run(prog, ins(1.5), branches=True) == {0: [1, 2, 3, 4], 1: [5, 6, 7, 8]}, 'EQ not taken'
    prog_ne = [mov(0, cc=True), bra(NE, 3), mov(1, out=1), mov(2, out=0)]
    assert 1 not in run(prog_ne, ins(-2.0), branches=True), 'NE taken on a negative value'
    # The condition lane is honoured: CC.y is undefined here.
    refused([mov(0, cc=True), bra(EQ, 3, (1, 1, 1, 1)), mov(1, out=1), mov(2, out=0)], ins(0.0),
            'undefined/nonfinite CC', branches=True)
    refused([mov(0, cc=True), bra(EQ, 3, (0, 1, 0, 0)), mov(1, out=1), mov(2, out=0)], ins(0.0),
            'non-replicated', branches=True)
    # An unconditional BRA reads no condition (any swizzle, CC undefined).
    assert run([bra(TR, 2, (0, 1, 2, 3)), mov(1, out=1), mov(2, out=0)], ins(0.0), branches=True) == {0: [1, 2, 3, 4]}
    refused(prog, ins(0.0), 'BRA (opt-in required)')
    refused([mov(0, cc=True), bra(EQ, 9), mov(1, out=1), mov(2, out=0)], ins(0.0),
            'outside the program', branches=True)
    # A backward branch that never exits is an error, never a result.
    refused([mov(0, cc=True), bra(TR, 0), mov(2, out=0)], ins(1.0), 'instructions executed',
            branches=True, max_steps=1000)
    # A backward branch that is not taken falls through exactly once.
    assert run([mov(0, cc=True), bra(EQ, 0), mov(2, out=0)], ins(1.0), branches=True) == {0: [1, 2, 3, 4]}
    print('VP instrument: branch controls PASS')


def main():
    if '--self-test-branches' in sys.argv:
        branches_selftest()
        return 0
    if '--self-test-indexed-constants' in sys.argv:
        indexed_constants_selftest()
        return 0
    if '--write-sources' in sys.argv:
        d = Path(sys.argv[sys.argv.index('--write-sources') + 1])
        d.mkdir(parents=True, exist_ok=True)
        for name, (decl, expr, _, _) in CASES.items():
            (d / (name + '.cg')).write_text(HEADER % (decl, expr))
        return 0
    indexed_constants_selftest()
    compiler = sys.argv[1]
    refdir = sys.argv[sys.argv.index('--reference-dir') + 1] if '--reference-dir' in sys.argv else None
    ok = True
    with tempfile.TemporaryDirectory() as tmp:
        for name, (decl, expr, _, _) in CASES.items():
            src = Path(tmp) / (name + '.cg')
            src.write_text(HEADER % (decl, expr))
            out = Path(tmp) / (name + '.vpo')
            rc = subprocess.run([compiler, '-p', 'sce_vp_rsx', '--emit-container',
                                 str(out), str(src)], capture_output=True).returncode
            if rc != 0 or not out.exists():
                print('  FAIL %-9s did not compile (exit %d)' % (name, rc))
                ok = False
                continue
            blob = out.read_bytes()
            good, detail = judge(blob, name)
            print('  %-4s %-9s ours      %s' % ('ok' if good else 'FAIL', name, detail))
            ok &= good
            # Negative control through the same decoder and judge.
            mutant, changed = scalar_sources_to_x(blob)
            caught, mdetail = judge(mutant, name)
            if name in ('lit2', 'lit3'):
                pass  # vector MULs only: no scalar-unit source to mutate
            elif not changed:
                print('  FAIL %-9s mutant changed nothing - control proves nothing' % name)
                ok = False
            elif caught:
                print('  FAIL %-9s lane-x mutant was ACCEPTED: %s' % (name, mdetail))
                ok = False
            else:
                print('  ok   %-9s lane-x mutant rejected' % name)
            if name == 'lit2.5':
                broken = established_controls(blob, name)
                for b in broken:
                    print('  FAIL measurement control: %s' % b)
                if not broken:
                    print('  ok   measurement controls: saturation, early END, missing END, COLOR0 redirect, NaN all rejected')
                ok &= not broken
            if refdir and (Path(refdir) / (name + '.vpo')).exists():
                rgood, rdetail = judge((Path(refdir) / (name + '.vpo')).read_bytes(), name)
                print('  %-4s %-9s reference %s' % ('ok' if rgood else 'FAIL', name, rdetail))
                ok &= rgood
    print('vp-pow-vector: %s' % ('PASS' if ok else 'FAIL'))
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main())
