#!/usr/bin/env python3
"""Loads of 0 into register parts that nothing wrote.

A register part that a fragment program did not write reads as 0 on the
hardware (measured for R1..R46 and H2..H47, also for a part that the program
writes after the read).  So the compiler leaves out `MOV R2.z, 0` when nothing
wrote R2.z before it.  This checks, on finished programs:

  - the load goes where it may, and the colours stay the same;
  - the program then really reads a part it did not write (the strict
    evaluator refuses it), so the check of the colours is not empty;
  - the load stays for a part that is written under a condition, for R0,
    before a texture read that is given its level, and with
    RSX_FP_ZERO_LOADS=0;
  - with RSX_FP_ZERO_LOADS=0 no program reads a part it did not write;
  - over the fragment shaders of the repository: a program with the step is the
    program without it minus loads of +0 and nothing else, and the step leaves
    programs with more than 12 registers alone (another number in
    RSX_FP_ZERO_LOADS is the limit, which shows that some would change).
"""
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources as F

# Two parts of two registers are 0; both registers are read as a whole.
TWO_ZEROS = '''float4 main(float2 uv : TEXCOORD0, float4 k : TEXCOORD1) : COLOR
{
    float3 a = float3(uv * k.x, 0.0);
    float3 b = float3(k.y, 0.0, k.z);
    float3 c = cross(a, b) + a * b.zxy;
    return float4(c, dot(a, b));
}
'''
# The part is 0 or, under a condition, something else: its 0 stays.
UNDER_CONDITION = '''float4 main(float2 uv : TEXCOORD0, float4 k : TEXCOORD1) : COLOR
{
    float s = 0.0;
    if (k.x > 0.5) s = uv.x;
    float3 a = float3(uv * k.y, s);
    return float4(a * a.zxy, s);
}
'''
# The 0 is part of the colour itself: R0 keeps it.
IN_THE_COLOUR = '''float4 main(float2 uv : TEXCOORD0, float4 k : TEXCOORD1) : COLOR
{
    return float4(uv * k.x, 0.0, k.y);
}
'''


def many_live(n):
    """n texture reads that are all needed until the end: n + 4 registers"""
    lines = ['float4 main(float2 uv : TEXCOORD0, float4 k : TEXCOORD1, uniform sampler2D t) : COLOR', '{',
             '    float3 a = float3(uv * k.x, 0.0);', '    float3 b = float3(k.y, 0.0, k.z);']
    lines += ['    float4 s%d = tex2D(t, uv + k.xy * %d.0);' % (i, i + 1) for i in range(n)]
    lines += ['    float4 q = ' + ' + '.join('s%d' % i for i in range(n)) + ';',
              '    float4 r = float4(cross(a, b) + a * b.zxy, dot(a, b)) * q;']
    lines += ['    r += s%d * s%d * q;' % (i, i) for i in range(n)]
    return '\n'.join(lines + ['    return r;', '}', ''])


# The 0 goes into texture reads that are given their level: it stays.
BEFORE_A_LEVEL = """float4 main(float2 uv : TEXCOORD0, float4 k : TEXCOORD1, uniform sampler2D t) : COLOR
{
    float4 p = float4(uv * k.x, 0.0, k.y);
    float4 q = float4(uv + k.zw, 0.0, k.x);
    return tex2Dlod(t, p) + tex2Dlod(t, q);
}
"""
INPUTS = [([0.5, -0.5, 1.0, -2.0], [-1.0, 0.5, 2.0, 0.5]), ([-0.5, 2.0, -1.0, 1.0], [1.0, -2.0, 1.5, -0.5]),
          ([2.0, 1.0, 0.5, -1.0], [-0.5, 1.5, 1.0, 2.0]), ([0.25, 1.0, -1.0, 2.0], [0.75, 0.0, 2.0, -1.0]),
          ([1.0, 0.5, 1.0, 1.0], [0.25, 1.0, -1.0, 2.0])]

failures = []


def check(name, ok, what):
    print(('PASS' if ok else 'FAIL') + ': %s: %s' % (name, what))
    if not ok:
        failures.append(name)


def build_file(compiler, src, out, limit):
    """limit: None as a user runs it, '0' with the loads kept, another number as the limit; None when refused"""
    out.unlink(missing_ok=True)
    env = {k: v for k, v in os.environ.items() if k not in ('RSX_FP_ZERO_LOADS', 'RSX_FP_COPIES', 'RSX_FP_REASSIGN', 'RSX_FP_FEW_LIVE_SMALL')}
    if limit is not None:
        env['RSX_FP_ZERO_LOADS'] = limit
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120, env=env)
    assert p.returncode in (0, 1), '%s: exit %d' % (src.name, p.returncode)
    return out.read_bytes() if p.returncode == 0 and out.exists() else None


def build(compiler, work, text, keep):
    src = work / 's.cg'
    src.write_text(text, encoding='utf-8')
    blob = build_file(compiler, src, work / 's.bin', '0' if keep else None)
    assert blob is not None, 'refused'
    return blob


def registers(blob):
    return blob[struct_at(blob) + 18]


def only_zero_loads_gone(kept, blob):
    """`blob` is `kept` without some instructions that are nothing but loads of +0"""
    try:
        return len(fp_eval.removed_zero_loads(kept, blob)) > 0
    except fp_eval.NotTheSameProgram:
        return False


def zero_loads(blob):
    """(register, lanes) of every instruction that is nothing but a load of a fixed +0"""
    return [(reg, ''.join('xyzw'[l] for l in lanes)) for _, reg, lanes in fp_eval.zero_loads(blob)]


def not_the_same(kept, blob):
    try:
        fp_eval.removed_zero_loads(kept, blob)
    except fp_eval.NotTheSameProgram:
        return True
    return False


def made(*rows):
    """a container from (instruction words, value block or None) rows; the last one ends the program"""
    words = []
    for i, (w, block) in enumerate(rows):
        w = list(w)
        w[0] = (w[0] & ~1) | (1 if i == len(rows) - 1 else 0)
        words += w + (list(block) if block is not None else [])
    return fp_eval._container(words)


def bits(x):
    return struct.unpack('>I', struct.pack('>f', x))[0]


def exception_checks():
    """The exception of the evaluator: who gets it, for what, and from where on."""
    E, T, K = fp_eval, F.TEMP, F.CONST
    zero, one, two = [0, 0, 0, 0], [bits(1.0)] * 4, [bits(2.0)] * 4
    load = (E._ins(E.MOV, 1, 0xF, [E._src(K)]), zero)                    # MOV R1, 0
    add1 = (E._ins(E.ADD, 0, 0xF, [E._src(T, 1), E._src(K)]), one)       # ADD R0, R1, 1
    add2 = (E._ins(E.ADD, 0, 0xF, [E._src(T, 1), E._src(K)]), two)       # ADD R0, R1, 2
    kept, gone = made(load, add1), made(add1)
    cuts = E.removed_zero_loads(kept, gone)
    inputs = {'TEX0': [0.0] * 4, 'TEX1': [0.0] * 4}
    check('exception', E.evaluate(gone, inputs, zero_parts=cuts) == [1.0] * 4, 'the cut program reads 0 with its cuts')

    def refuses(blob, parts=(), kind=E.UndefinedValue):
        try:
            E.evaluate(blob, inputs, zero_parts=parts)
        except kind:
            return True
        return False
    check('exception', refuses(gone), 'and is refused without them')
    check('exception', refuses(made(add2)), 'another program that reads the same part is refused: nothing is remembered')
    # What may not count as a load of +0.
    with_cc = list(load[0]); with_cc[0] |= 1 << 8
    no_dest = E._ins(E.MOV, 1, 0xF, [E._src(K)], out_none=1)
    no_lane = E._ins(E.MOV, 1, 0x0, [E._src(K)])
    mixed = (E._ins(E.MOV, 1, 0x3, [E._src(K)]), [0, bits(1.0), 0, 0])
    minus = (E._ins(E.MOV, 1, 0xF, [E._src(K)]), [0x80000000] * 4)
    negated = E._ins(E.MOV, 1, 0xF, [E._src(K, neg=1)])
    under = list(load[0]); under[1] = (under[1] & ~(7 << 18)) | (1 << 18)
    for name, row in (('writes the condition code', (with_cc, zero)), ('has no destination', (no_dest, zero)),
                      ('writes no lane', (no_lane, zero)), ('loads 0 and 1', mixed), ('loads -0', minus),
                      ('negates', (negated, zero)), ('stands under a condition', (under, zero))):
        check('exception', not_the_same(made(row, add1), made(add1)), 'a MOV that %s is not a load of +0' % name)
    check('exception', not_the_same(made(load, add1), made(add2)), 'a changed value is not the same program')
    check('exception', not_the_same(made(add1), made(load, add1)), 'a program with an instruction in front is not the same')
    longer = made(add2, add1)
    tail = list(add1[0]) + list(add1[1])
    tail[0] |= 1
    check('exception', not_the_same(longer, E._container(list(F.ucode_words(longer)) + tail)),
          'a program with an instruction behind is not the same')
    # A result of the program is never filled by a cut.
    out0 = (E._ins(E.MOV, 0, 0xF, [E._src(K)]), zero)                    # MOV R0, 0
    side = (E._ins(E.MOV, 1, 0xF, [E._src(K)]), one)                     # MOV R1, 1
    check('exception', not_the_same(made(out0, side), made(side)), 'a load of 0 into R0 is not one that may go')
    for name, half, reg in (('H0', 1, 0), ('H1', 1, 1)):
        h = (E._ins(E.MOV, reg, 0xF, [E._src(K)], half=half), zero)
        check('exception', not_the_same(made(h, side), made(side)), 'nor one into %s' % name)
    r2 = (E._ins(E.MOV, 2, 0xF, [E._src(K)]), zero)                      # MOV R2, 0: a second colour target
    try:
        E.evaluate(made(side), inputs, color=1, zero_parts=E.removed_zero_loads(made(r2, side), made(side)))
        strict = False
    except E.UndefinedValue:
        strict = True
    check('exception', strict, 'a cut does not fill the second colour target')
    # The other view of the register is written before the read.
    half = (E._ins(E.MOV, 2, 0xF, [E._src(K)], half=1), one)             # MOV H2, 1
    aliased = made(half, add1)
    check('exception', refuses(aliased, E.removed_zero_loads(made(load, half, add1), aliased), E.Unmodelled),
          'no 0 for R1 after H2 was written')
    # A read before the place where the load stood.
    early = (E._ins(E.ADD, 2, 0xF, [E._src(T, 1), E._src(K)]), one)      # ADD R2, R1, 1
    before = made(early, add1)
    check('exception', refuses(before, E.removed_zero_loads(made(early, load, add1), before)),
          'no 0 for a read that stands before the load')
    try:
        E.evaluate(gone, inputs, zero_parts={('R', 1, lane, 0) for lane in range(4)})
        typed = False
    except TypeError:
        typed = True
    except E.UndefinedValue:
        typed = False
    check('exception', typed, 'a list of parts that removed_zero_loads did not make is not taken')


def count(blob):
    return len(list(F.instructions(F.ucode_words(blob))))


def colours(blob, parts=()):
    return [fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': u}, zero_parts=parts) for t, u in INPUTS]


def refused(blob, parts=()):
    try:
        colours(blob, parts)
    except fp_eval.UndefinedValue:
        return True
    return False


def without_instruction(blob, index):
    """The program with one instruction taken out: a planted fault."""
    head = int.from_bytes(blob[20:24], 'big')
    at, size = int.from_bytes(blob[28:32], 'big'), int.from_bytes(blob[24:28], 'big')
    assert at + size == len(blob), 'the microcode is the last block'
    spans, pos = [], 0
    for w, const in F.instructions(F.ucode_words(blob)):
        n = 32 if const is not None else 16
        spans.append((pos, n))
        pos += n
    a, n = spans[index]
    out = bytearray(blob[:at + a] + blob[at + a + n:])
    out[8:12] = len(out).to_bytes(4, 'big')
    out[24:28] = (size - n).to_bytes(4, 'big')
    out[head:head + 4] = (len(spans) - 1).to_bytes(4, 'big')
    return bytes(out)


def main():
    compiler = sys.argv[1]
    os.environ.pop('RSX_FP_ZERO_LOADS', None)
    with tempfile.TemporaryDirectory() as d:
        work = Path(d)
        kept, gone = build(compiler, work, TWO_ZEROS, True), build(compiler, work, TWO_ZEROS, False)
        check('two_zeros', len(zero_loads(kept)) == 2 and not refused(kept),
              'with the switch: two loads of 0, and no read of a part that nothing wrote (%s)' % zero_loads(kept))
        check('two_zeros', zero_loads(gone) == [] and count(gone) == count(kept) - 2,
              'both loads go: %d instructions, %d with the switch' % (count(gone), count(kept)))
        check('two_zeros', refused(gone), 'the program reads parts it did not write')
        parts = fp_eval.removed_zero_loads(kept, gone)
        check('two_zeros', len(parts) == 2 and colours(gone, parts) == colours(kept), 'the same colours, with exactly the two parts allowed')
        # Planted fault: a real write taken out of the new program is still refused.
        victims = [i for i, (w, c) in enumerate(F.instructions(F.ucode_words(gone)))
                   if (w[0] >> 24) & 0x3F == 0x01 and c is None and ((w[0] >> 1) & 0x3F) != 0]
        check('two_zeros', bool(victims) and refused(without_instruction(gone, victims[0]), parts),
              'a program that lost a real write is refused although the two parts are allowed')
        check('two_zeros', not_the_same(kept, without_instruction(gone, victims[0])),
              'and that program is not the kept one minus loads of +0')
        one_cut = without_instruction(kept, [i for i, (w, c) in enumerate(F.instructions(F.ucode_words(kept)))
                                             if c is not None and (w[0] >> 24) & 0x3F == 1][0])
        check('two_zeros', colours(one_cut, fp_eval.removed_zero_loads(kept, one_cut)) == colours(kept),
              'control: the same cut of a load of 0 passes with its part allowed')

        # A uniform is not a fixed 0, although its place holds zeros.
        uniform = build(compiler, work, 'float4 main(float4 t : TEXCOORD0, uniform float4 k) : COLOR { return k; }\n', True)
        loads = [i for i, (w, c) in enumerate(F.instructions(F.ucode_words(uniform))) if c is not None]
        check('uniform', len(loads) == 1 and zero_loads(uniform) == [],
              'the load of a uniform is no load of 0 (%s)' % zero_loads(uniform))
        check('uniform', count(uniform) > 1 and not_the_same(uniform, without_instruction(uniform, loads[0])),
              'and a program without that load is not the kept one minus loads of +0')

        # The places that a uniform fills move with the instructions.
        with_g = TWO_ZEROS.replace('float4 k : TEXCOORD1', 'float4 k : TEXCOORD1, uniform float4 g').replace('return float4(', 'return g + float4(')
        kept_g, gone_g = build(compiler, work, with_g, True), build(compiler, work, with_g, False)
        sites, was = fp_eval._patch_sites(gone_g), fp_eval._patch_sites(kept_g)
        check('patch_places', len(fp_eval.removed_zero_loads(kept_g, gone_g)) > 0 and sites != was and sum(map(len, sites)) > 0,
              'a program with a uniform loses its loads of 0, and the places of the uniform move (%s to %s)' % (was, sites))
        entry = [struct.unpack_from('>I', gone_g, struct.unpack_from('>I', gone_g, 16)[0] + 48 * i + 24)[0]
                 for i in range(len(sites)) if sites[i]][0]
        stale = bytearray(gone_g)
        struct.pack_into('>I', stale, entry + 4, [x for x in was if x][0][0])
        check('patch_places', not_the_same(kept_g, bytes(stale)), 'a place that stayed where it was is refused')
        lost = bytearray(gone_g)
        struct.pack_into('>I', lost, entry, 0)
        check('patch_places', not_the_same(kept_g, bytes(lost)), 'a uniform without its place is refused')

        exception_checks()
        check('two_zeros', gone[struct_at(gone) + 18] == kept[struct_at(kept) + 18], 'the same register count')

        kept, now = build(compiler, work, UNDER_CONDITION, True), build(compiler, work, UNDER_CONDITION, False)
        check('under_condition', len(zero_loads(kept)) == 1 and now == kept,
              'the 0 of a part that is written under a condition stays (%s)' % zero_loads(now))
        check('under_condition', not refused(now), 'no read of a part that nothing wrote')

        kept, now = build(compiler, work, IN_THE_COLOUR, True), build(compiler, work, IN_THE_COLOUR, False)
        check('in_the_colour', [r for r, _ in zero_loads(kept)] == [0] and now == kept,
              'the 0 in R0 stays (%s)' % zero_loads(now))
        src = work / 'l.cg'
        src.write_text(BEFORE_A_LEVEL, encoding='utf-8')
        kept, now = (build_file(compiler, src, work / 'l.bin', limit) for limit in ('0', None))
        os.environ['RSX_FP_ZERO_LOADS_LEVEL'] = '0'
        free = build_file(compiler, src, work / 'l.bin', None)
        del os.environ['RSX_FP_ZERO_LOADS_LEVEL']
        check('before_a_level', len(zero_loads(kept)) == 2 and now == kept,
              'the 0 before a texture read with a given level stays (%s)' % zero_loads(now))
        check('before_a_level', free != kept and only_zero_loads_gone(kept, free),
              'control: without that rule one would go (%s)' % zero_loads(free))

        # The shaders of the repository.
        corpus = Path(__file__).resolve().parents[2] / 'tools/rsx-cg-compiler/tests/shaders'
        changed = seen = 0
        wrong = []
        for src in sorted(corpus.glob('*_f.cg')) + sorted(corpus.glob('*.fcg')):
            kept, now, wide = (build_file(compiler, src, work / 'c.bin', limit) for limit in ('0', None, '48'))
            if kept is None or now is None or wide is None:
                if not (kept is None and now is None and wide is None):
                    wrong.append(src.name + ': acceptance changed')
                continue
            seen += 1
            for other in (now, wide):
                if other != kept and not (registers(other) == registers(kept) and only_zero_loads_gone(kept, other)):
                    wrong.append(src.name + ': more than loads of +0 differs')
            if registers(kept) > 12:
                if now != kept:
                    wrong.append(src.name + ': changed with %d registers' % registers(kept))
            elif now != wide:
                wrong.append(src.name + ': the limit changed a program with %d registers' % registers(kept))
            changed += now != kept
        check('repository', not wrong, '%d shaders, %d with fewer loads, each the same program minus loads of +0 %s'
              % (seen, changed, wrong[:3] if wrong else ''))
        check('repository', changed > 0, 'some of them change')

        # The limit: 12 registers yes, 13 no; with a higher limit 13 as well.
        src = work / 'm.cg'
        src.write_text(many_live(9), encoding='utf-8')
        kept, now = (build_file(compiler, src, work / 'm.bin', limit) for limit in ('0', None))
        check('limit', registers(kept) == 12 and now != kept and only_zero_loads_gone(kept, now),
              'a program with 12 registers loses its loads of 0 (%d registers)' % registers(kept))
        src.write_text(many_live(10), encoding='utf-8')
        kept, now, wide = (build_file(compiler, src, work / 'm.bin', limit) for limit in ('0', None, '48'))
        check('limit', registers(kept) == 13 and now == kept, 'a program with 13 registers keeps them (%d registers)' % registers(kept))
        check('limit', wide != kept and only_zero_loads_gone(kept, wide), 'and would lose them with a limit of 48')
    print('fp-zero-loads: ' + ('FAIL ' + ' '.join(sorted(set(failures))) if failures else 'PASS'))
    return 1 if failures else 0


def struct_at(blob):
    return int.from_bytes(blob[20:24], 'big')


if __name__ == '__main__':
    sys.exit(main())
