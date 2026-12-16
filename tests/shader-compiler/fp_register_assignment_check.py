"""The last step of the fragment back end gives finished programs new registers.

For each program: the one the step started from and the one it made hold the
same value at every read (fp_value_flow.py), have the same instructions, and
give the same numbers for negative, fractional and large inputs; the result
needs fewer registers than the program without the step and is not longer.  The
value check itself is run on planted faults, each of which it must report.
"""

import os
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

import fp_eval
import fp_sources as F
import fp_value_flow as V

HEAD = 'float4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR { '
# name: (source, the registers it may need at most with the step, whether the step must change it)
SHADERS = {
    'scalar_beside_vector': (HEAD + '''
        float3 a = t.xyz + 0.5; float3 b = u.xyz - 0.25; float p = t.w * 0.5; float q = u.w + 2;
        a = a * b + p; b = b * a + q; p = p * q + a.x; q = q * p + b.y;
        a = a * q + b; b = b * p + a; p = p + q * b.z; q = q * a.z + p;
        return float4(a * p + b * q, p * q); }''', 3, True),
    'results_of_dots_and_divisions': (HEAD + '''
        float3 a = t.xyz * u.w + 1; float3 b = u.yzx + t.w;
        float p = dot(a, b); float q = a.x / (abs(b.y) + 1); float r = dot(b, b) + 1;
        a = a * p + b; b = b * q + a / r; p = p * q + r; q = dot(a.xy, b.yz) + p; r = r + q / (p * p + 1);
        return float4(a * p + b * r, q + r); }''', 4, False),
    'select': (HEAD + '''
        float3 a = t.xyz; float3 b = u.xyz; float p = t.w; float q = u.w;
        if (a.x > b.x) p = q * 2; a = a * p + b; if (p > q) q = p - a.y; b = b * q + a;
        p = p + b.z * q; a = a + b * p; q = (p < a.x) ? q * a.z : p;
        return float4(a * q + b, p + q); }''', 5, False),
    'loop': (HEAD + '''
        float3 a = t.xyz * 0.1; float3 b = u.xyz * 0.1; float p = t.w * 0.1; float q = 0.25;
        for (int i = 0; i < 60; i++) { a = frac(a * b + p); p = frac(p * q + a.y); b = frac(b + a * q); q = frac(q + p * b.x); }
        return float4(a + b * p, q); }''', 5, False),
    'colours_and_depth': ('''void main(float4 t : TEXCOORD0, float4 u : TEXCOORD1,
        out float4 c0 : COLOR0, out float4 c1 : COLOR1, out float d : DEPTH) {
        float3 a = t.xyz * u.w; float p = t.w + 0.5; float3 b = u.xyz * p; float q = p * u.x;
        a = a * q + b; p = p * a.x + q; b = b * p + a; q = q + p * b.y;
        c0 = float4(a * q, p); c1 = float4(b, q * p); d = p * 0.25 + q; }''', 6, False),
    'half_colour': ('''half4 main(float4 t : TEXCOORD0, float4 u : TEXCOORD1) : COLOR {
        half3 a = t.xyz; half3 b = u.xyz; half p = t.w; half q = u.w;
        a = a * b + p; b = b * a + q; p = p * q + a.x; q = q * p + b.y; a = a * q + b;
        return half4(a * p + b, q); }''', 5, False),
}
INPUTS = [([0.25, -0.75, 1.5, -2.125], [-1.25, 0.5, 3.75, 0.125]), ([-3.5, 2.25, -0.0625, 0.875], [0.75, -2.5, 1.125, -1.75]),
          ([17.5, -40.25, 8.0, 3.375], [-12.75, 6.5, -0.5, 21.0]), ([0.0, 1.0, -1.0, 2.0], [1.0, 0.0, 2.0, -1.0])]


def build(compiler, work, text, mode, *more):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    return build_file(compiler, src, out, mode, *more)


def build_file(compiler, src, out, mode, *more):
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_fp_rsx', *more, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=120, env=dict(os.environ, RSX_FP_REASSIGN=mode))
    assert p.returncode in (0, 1) and (p.returncode == 0) == out.exists(), p.stderr[-400:]
    return out.read_bytes() if out.exists() else None


def counts(blob):
    return (len(V.program(blob)), blob[struct.unpack_from('>I', blob, 20)[0] + 18])


def numbers(blob):
    out = []
    for t, u in INPUTS:
        for colour in range(1 + (b'COLOR1\0' in blob)):
            try:
                out.append(fp_eval.evaluate(blob, {'TEX0': t, 'TEX1': u}, color=colour))
            except fp_eval.Unmodelled as e:
                out.append(str(e).split(' ')[0])
    return out


def with_words(blob, words):
    at, size = struct.unpack_from('>2I', blob, 24)[::-1]
    return blob[:at] + b''.join(struct.pack('>I', F.unswap(w)) for w in words) + blob[at + size:]


def planted(blob):
    """Every program that differs from `blob` in one register, one read lane or one written lane."""
    words, at = F.ucode_words(blob), 0
    for w, const, _ in V.program(blob):
        op = (w[0] >> 24) & 0x3F
        if not V.branch(w) and op not in V.NONE:
            def change(k, value, what):
                new = list(words)
                new[at + k] = value
                return with_words(blob, new), 'instruction at word %d: %s' % (at, what)
            if V.destination(w):
                yield change(0, w[0] ^ (1 << 1), 'written register')
                lanes = V.destination(w)[2]
                if len(lanes) == 1:
                    yield change(0, (w[0] & ~(0xF << 9)) | 1 << (9 + (lanes[0] + 1) % 4), 'written lane')
            for slot in range(1, V.arity(op) + 1):
                if w[slot] & 3 == F.TEMP:
                    yield change(slot, w[slot] ^ (1 << 2), 'register of source %d' % slot)
                if op in V.FETCH:
                    continue             # which lanes a fetch reads is not in the words
                for _, lane in V.reads(w, slot)[:1]:
                    yield change(slot, w[slot] ^ (1 << (9 + 2 * lane)), 'lane of source %d' % slot)
        at += 4 if const is None else 8


def main(compiler):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        faults = missed = changed = 0
        for name, (text, most, must) in SHADERS.items():
            without, start, made = (build(compiler, work, text, mode) for mode in ('0', 'from', '1'))
            assert made, name + ': refused'
            V.compare(start, made)
            a, b = counts(without), counts(made)
            assert b[1] <= most and b[0] <= a[0], '%s: %s became %s, at most %d registers' % (name, a, b, most)
            assert made == without or b[1] < a[1], name + ': changed without a lower register count'
            assert made != without or not must, name + ': the step left it alone'
            assert numbers(made) == numbers(without), '%s: %s became %s' % (name, numbers(without), numbers(made))
            assert build(compiler, work, text, '1') == made, name + ': two runs differ'
            assert build(compiler, work, text, '1', '-O0') == build(compiler, work, text, '0', '-O0'), name + ': -O0 runs the step'
            assert V.compare(made, made) == 0
            for blob, what in planted(made):
                faults += 1
                try:
                    V.compare(made, blob)
                except V.Difference:
                    continue
                missed += 1
                print('FAIL: %s: planted fault not seen, %s' % (name, what))
            print('PASS: %s, %d registers instead of %d, %d instructions' % (name, b[1], a[1], b[0]), flush=True)
        assert not missed and faults > 200, '%d of %d planted faults not seen' % (missed, faults)
        print('PASS: the value check reports all %d planted faults' % faults)

        corpus = Path(__file__).resolve().parents[2] / 'tools/rsx-cg-compiler/tests/shaders'
        seen = 0
        for src in sorted(corpus.glob('*_f.cg')) + sorted(corpus.glob('*.fcg')):
            without, start, made = (build_file(compiler, src, work / 'c.bin', mode) for mode in ('0', 'from', '1'))
            assert (without is None) == (made is None) == (start is None), src.name + ': acceptance changed'
            if made is None:
                continue
            seen += 1
            if made == without:
                continue
            changed += 1
            V.compare(start, made)
            a, b = counts(without), counts(made)
            assert b[1] < a[1] and b[0] <= a[0], '%s: %s became %s' % (src.name, a, b)
        assert seen > 100 and changed, (seen, changed)
        print('PASS: %d shaders of the repository, %d with fewer registers, every value followed' % (seen, changed))


if __name__ == '__main__':
    main(sys.argv[1])
