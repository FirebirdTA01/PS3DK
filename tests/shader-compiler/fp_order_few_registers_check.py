"""Up to 17 registers the fragment back end tries its order for few live results too.

The order is kept only when the finished program has fewer registers and not
one instruction more than the finished program without it, and when it does not
change what an output register holds outside the lanes the shader set.  This
test states that rule in both directions:

  - over the fragment shaders of the repository: where the program differs from
    the one built with RSX_FP_FEW_LIVE_SMALL=0, it has fewer registers and is
    not longer, and gives the same colours for the inputs the evaluator can
    calculate; some programs change;
  - a program whose order would cost instructions stays as it was, and with
    that condition switched off (RSX_FP_FEW_LIVE_SMALL_CHECKS) it is longer;
  - a shader that sets one lane of its colour: without the order nothing writes
    the second lane, and with that condition switched off the program writes it;
  - a program whose colour keeps, in one lane, what a write of several lanes
    left there stays as it was, and with that condition switched off it changes;
  - a shader that sets its colour in part (a scalar colour, or one or two lanes
    of a float4): its other lanes end with a temporary, and which one depends
    on the order.  It stays as it was; with that condition switched off the
    lanes the shader did not set come out different.  A shader that sets all
    four lanes still gets the order, with or without a comparison that leaves
    its result in the half view of the colour register.  A half colour set in
    part, whose other lanes are used through the full view, stays as well.
"""
import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources as F

# One lane of the colour is set.  With the order, the register step would put a
# part of the sum into the second lane of the colour register.
ONE_LANE = '''void main(in float t : TEXCOORD0, out float o : COLOR)
{
    float outside = step(t, 0.25) + step(0.75, t);
    o = abs(t) + outside * 3.0;
}
'''
# The colour is set in part.  PART holds (name, source, the lanes the shader sets,
# what switching the fourth condition off must do).
_HEAD = 'void main(in float4 t : TEXCOORD0, out float%s o : COLOR) { '
_STEPS = 'float v = (t.z+0.25)*(t.x+t.x)+(step(t.y,0.6)+step(0.75,t.x))*(t.x+step(0.4,t.z)); '
_PLAIN = ('float v = ((frac(t.z))+(t.w/t.z))*((floor(t.y))+(min(t.z,t.w)))'
          '+((saturate(t.w))+(min(t.w,1.0)))*((t.y*t.z)+(t.x/t.w)); ')
PART = (
    ('scalar', _HEAD % '' + 'o = (abs(t.w)+(t.z+0.25))*(abs(t.x)+step(t.x,0.25))'
                            ' + (step(t.y,0.6)+step(0.75,t.x))*(abs(t.y)+step(0.4,t.z)); }', (0,)),
    ('one lane of four', _HEAD % '4' + _STEPS + 'o.x = v; }', (0,)),
    ('two lanes of four', _HEAD % '4' + _STEPS + 'o.xy = float2(v,v); }', (0, 1)),
    # no comparison, so nothing is written through the half view: what declines
    # this one is the read of a lane after its last write
    ('one lane of four, full registers only', _HEAD % '4' + _PLAIN + 'o.x = v; }', (0,)),
)
WHOLE = (
    ('full registers only', _HEAD % '4' + _PLAIN + 'o.xyz = float3(v,v,v); o.w = 1.0; }'),
    ('with a result in the half view', _HEAD % '4' + _STEPS + 'o.xyz = float3(v,v,v); o.w = 1.0; }'),
)
# A half colour of which two lanes are set: the colour is in H0, and the lanes
# the shader did not set are read and written through R0, the other view of
# the same bits.  Only the rule for the other view declines this one.
OTHER_VIEW = (_HEAD % '4').replace('float4 o', 'half4 o') + _STEPS + 'o.x = abs(v); o.y = 1.0; }'
LONGER = ('fp_refract_root_f.cg', 'fp_normalized_phong_vecinsert_f.cg')
LEFT_OVER = ('fp_fog_after_kill_f.cg', 'fp_fog_distinct_inputs_f.cg')
INPUTS = [{'TEX%d' % n: [0.3 + 0.1 * n, 0.6 - 0.05 * n, 0.1 * n - 0.2, 0.9] for n in range(8)},
          {'TEX%d' % n: [-0.5 + 0.2 * n, 2.0, 0.25 * n, -1.5] for n in range(8)}]
for one in INPUTS:
    one.update(COL0=[0.2, 0.4, 0.6, 0.8], COL1=[0.9, 0.1, 0.5, 0.3])

failed = []


def check(name, ok, what):
    print('%s: %s: %s' % ('PASS' if ok else 'FAIL', name, what), flush=True)
    if not ok:
        failed.append(name)


def build_file(compiler, src, out, **switches):
    out.unlink(missing_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith('RSX_FP_')}
    env.update(switches)
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120, env=env)
    assert p.returncode in (0, 1), '%s: exit %d' % (src.name, p.returncode)
    return out.read_bytes() if p.returncode == 0 and out.exists() else None


def counts(blob):
    return len(list(F.instructions(F.ucode_words(blob)))), blob[struct.unpack_from('>I', blob, 20)[0] + 18]


def colours(blob, lanes=(0, 1, 2, 3)):
    """the colours for INPUTS, or None where the evaluator cannot calculate the program"""
    try:
        return [fp_eval.evaluate(blob, one, out_lanes=lanes) for one in INPUTS]
    except (fp_eval.Unmodelled, KeyError):
        return None


def colour_lanes_written(blob):
    half = 1 if blob[struct.unpack_from('>I', blob, 20)[0] + 19] else 0
    lanes = 0
    for w, _ in F.instructions(F.ucode_words(blob)):
        if not (w[2] >> 31) and not (w[0] >> 30) & 1 and (w[0] >> 1) & 0x3F == 0 and (w[0] >> 7) & 1 == half:
            lanes |= (w[0] >> 9) & 15
    return lanes


def half_view_writes(blob):
    """writes to H0 or H1, the half view of R0"""
    return sum(1 for w, _ in F.instructions(F.ucode_words(blob))
               if not (w[2] >> 31) and not (w[0] >> 30) & 1 and (w[0] >> 7) & 1 and (w[0] >> 1) & 0x3F < 2)


def left_over(blob):
    """an instruction is the last writer of one lane of the colour, but not of all the lanes it writes there"""
    half = 1 if blob[struct.unpack_from('>I', blob, 20)[0] + 19] else 0
    writes = [(w[0] >> 9) & 15 for w, _ in F.instructions(F.ucode_words(blob))
              if not (w[2] >> 31) and not (w[0] >> 30) & 1 and (w[0] >> 1) & 0x3F == 0 and (w[0] >> 7) & 1 == half]
    later = 0
    for lanes in reversed(writes):
        last = lanes & ~later
        if last and last != lanes:
            return True
        later |= lanes
    return False


def main():
    compiler = sys.argv[1]
    corpus = Path(__file__).resolve().parents[2] / 'tools/rsx-cg-compiler/tests/shaders'
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        out = work / 'o.bin'

        # The shaders of the repository.
        seen = changed = by_value = 0
        wrong = []
        for src in sorted(corpus.glob('*_f.cg')) + sorted(corpus.glob('*.fcg')):
            off, now = build_file(compiler, src, out, RSX_FP_FEW_LIVE_SMALL='0'), build_file(compiler, src, out)
            if off is None or now is None:
                if not (off is None and now is None):
                    wrong.append(src.name + ': acceptance changed')
                continue
            seen += 1
            if now == off:
                continue
            changed += 1
            a, b = counts(off), counts(now)
            if not (b[1] < a[1] and b[0] <= a[0]):
                wrong.append('%s: %s became %s' % (src.name, a, b))
            if colour_lanes_written(now) != colour_lanes_written(off) or left_over(now) or left_over(off):
                wrong.append(src.name + ': the colour register is written in another way')
            # By value, with the loads of 0 kept so that the evaluator stays strict.
            strict = [build_file(compiler, src, out, RSX_FP_ZERO_LOADS='0', **s)
                      for s in ({'RSX_FP_FEW_LIVE_SMALL': '0'}, {})]
            lanes = [l for l in range(4) if colour_lanes_written(strict[0]) >> l & 1]
            was, got = (colours(x, lanes) for x in strict)
            if was is not None and got is not None:
                by_value += 1
                if was != got:
                    wrong.append(src.name + ': other colours')
        check('repository', not wrong, '%d shaders, %d with fewer registers and not longer, %d of them the same by value %s'
              % (seen, changed, by_value, wrong[:3] if wrong else ''))
        check('repository', changed >= 10 and by_value >= 5, 'enough of them change and are calculated')

        # Longer: the order has fewer registers, the finished program more instructions.
        for name in LONGER:
            src = corpus / name
            off, now, free = (build_file(compiler, src, out, **s) for s in
                              ({'RSX_FP_FEW_LIVE_SMALL': '0'}, {}, {'RSX_FP_FEW_LIVE_SMALL_CHECKS': '14'}))
            a, c = counts(off), counts(free)
            check('longer', now == off, '%s stays as it was (%d instructions, %d registers)' % (name, a[0], a[1]))
            check('longer', c[1] < a[1] and c[0] > a[0],
                  'control: without that condition it has %d registers and %d instructions' % (c[1], c[0]))

        # A lane of the colour that the shader did not set.
        src = work / 'one.cg'
        src.write_text(ONE_LANE, encoding='utf-8')
        off, now, free = (build_file(compiler, src, out, RSX_FP_ZERO_LOADS='0', **s) for s in
                          ({'RSX_FP_FEW_LIVE_SMALL': '0'}, {}, {'RSX_FP_FEW_LIVE_SMALL_CHECKS': '5'}))
        check('one_lane', now == off and colour_lanes_written(off) == 1,
              'the program stays as it was and writes the first lane of the colour only')
        # The control below drops the fourth condition too, so this condition
        # is shown to hold the program by itself, with the fourth one off.
        check('one_lane', build_file(compiler, src, out, RSX_FP_ZERO_LOADS='0', RSX_FP_FEW_LIVE_SMALL_CHECKS='7') == off,
              'it stays with this condition and without the fourth one')
        check('one_lane', counts(free)[1] < counts(off)[1] and colour_lanes_written(free) & ~1,
              'control: without that condition it has %d registers instead of %d and writes lanes %x of the colour'
              % (counts(free)[1], counts(off)[1], colour_lanes_written(free)))
        check('one_lane', colours(free, (0,)) == colours(off, (0,)) and colours(off, (0,)) is not None,
              'control: the first lane is the same in both, so only the other lane is at stake')
        try:
            fp_eval.evaluate(off, INPUTS[0], out_lanes=(1,))
            unwritten = False
        except fp_eval.UndefinedValue:
            unwritten = True
        check('one_lane', unwritten and colours(free, (1,)) is not None,
              'nothing writes the second lane as it is; the program of the control would put %s there'
              % [c[0] for c in colours(free, (1,)) or []])

        # A lane of the colour that keeps what a write of several lanes left there.
        for name in LEFT_OVER:
            src = corpus / name
            off, now, free = (build_file(compiler, src, out, **s) for s in
                              ({'RSX_FP_FEW_LIVE_SMALL': '0'}, {}, {'RSX_FP_FEW_LIVE_SMALL_CHECKS': '3'}))
            check('left_over', now == off and left_over(off), '%s stays as it was' % name)
            check('left_over', build_file(compiler, src, out, RSX_FP_FEW_LIVE_SMALL_CHECKS='7') == off,
                  '%s stays with this condition and without the fourth one' % name)
            check('left_over', free != off and counts(free)[1] < counts(off)[1],
                  'control: without that condition it changes (%d registers instead of %d)'
                  % (counts(free)[1], counts(off)[1]))

        # A colour that the shader sets in part.
        src = work / 'part.cg'
        for name, text, set_lanes in PART:
            src.write_text(text, encoding='utf-8')
            off, now, free = (build_file(compiler, src, out, RSX_FP_ZERO_LOADS='0', **s) for s in
                              ({'RSX_FP_FEW_LIVE_SMALL': '0'}, {}, {'RSX_FP_FEW_LIVE_SMALL_CHECKS': '7'}))
            check('part', now == off, '%s: the program stays as it was (%d registers)' % (name, counts(off)[1]))
            others = tuple(l for l in range(4) if l not in set_lanes)
            a, b = colours(off), colours(free)
            check('part', counts(free)[1] < counts(off)[1] and counts(free)[0] <= counts(off)[0]
                  and a is not None and b is not None
                  and [[c[l] for l in set_lanes] for c in a] == [[c[l] for l in set_lanes] for c in b]
                  and [[c[l] for l in others] for c in a] != [[c[l] for l in others] for c in b],
                  'control: without that condition it has %d registers instead of %d, the lanes the shader set are '
                  'the same and the others are not (%s, then %s)'
                  % (counts(free)[1], counts(off)[1], a and [round(x, 4) for x in a[0]], b and [round(x, 4) for x in b[0]]))
            if 'full registers only' in name:
                alone = build_file(compiler, src, out, RSX_FP_ZERO_LOADS='0', RSX_FP_FEW_LIVE_SMALL_CHECKS='13')
                check('part', half_view_writes(off) == 0 and alone == off,
                      '%s: nothing writes the half view, and the fourth condition alone keeps the program' % name)
        src.write_text(OTHER_VIEW, encoding='utf-8')
        off, now, free = (build_file(compiler, src, out, RSX_FP_ZERO_LOADS='0', **s) for s in
                          ({'RSX_FP_FEW_LIVE_SMALL': '0'}, {}, {'RSX_FP_FEW_LIVE_SMALL_CHECKS': '7'}))
        in_half = bool(off[struct.unpack_from('>I', off, 20)[0] + 19])
        check('other_view', now == off and in_half and colour_lanes_written(off) == 3,
              'a half colour with two lanes set stays as it was (%d registers, the colour in H0, lanes %x written there)'
              % (counts(off)[1], colour_lanes_written(off)))
        check('other_view', counts(free)[1] < counts(off)[1] and counts(free)[0] <= counts(off)[0]
              and colour_lanes_written(free) == 3,
              'control: without that condition it has %d registers instead of %d'
              % (counts(free)[1], counts(off)[1]))
        for name, text in WHOLE:
            src.write_text(text, encoding='utf-8')
            off, now = (build_file(compiler, src, out, RSX_FP_ZERO_LOADS='0', **s) for s in
                        ({'RSX_FP_FEW_LIVE_SMALL': '0'}, {}))
            a, b = colours(off), colours(now)
            check('whole', counts(now)[1] < counts(off)[1] and counts(now)[0] <= counts(off)[0]
                  and a is not None and a == b
                  and (half_view_writes(off) > 0) == ('half view' in name),
                  '%s: all four lanes set, %d registers instead of %d, the same colours, %d writes to the half view'
                  % (name, counts(now)[1], counts(off)[1], half_view_writes(off)))

    print('fp-order-few-registers: ' + ('FAIL (%d)' % len(failed) if failed else 'PASS'))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
