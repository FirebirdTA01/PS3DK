"""A fragment schedule that keeps more values live than the lowered order
loses to it (fragment-lowered-order).

The latency schedule pulls independent work early and keeps its results
live; on a loop whose steps share a value between two accumulations it kept
every step's value live at once.  The program is now also built in the order
it was lowered in, and that build is kept where it emits no more registers and
no more instructions than the schedule.

  taps    two accumulations over twelve shared frac() steps, one picked per
          pixel: judged by VALUE with the evaluator against a plain Python
          rendering (dyadic inputs, so every expected value is exact in
          binary32), at the default level and at -O4, and held to 6
          registers (the schedule alone needed 16).
  blur    the same shape over texture fetches (two_blur_taps_f.cg), which
          the evaluator cannot sample: held to 8 registers (15 before) at
          the default level and at -O4.
"""
import argparse
import math
import struct
import subprocess
import tempfile
from pathlib import Path

import fp_eval

ROOT = Path(__file__).resolve().parents[2]
BLUR = ROOT / 'tools/rsx-cg-compiler/tests/shaders/order/two_blur_taps_f.cg'
TAPS = '''float4 main(float2 p : TEXCOORD0, float4 q : TEXCOORD1) : COLOR {
    float2 d = q.xy * 0.25;
    float2 a = 0;
    float2 b = 0;
    for (int i = 0; i < 12; i++) {
        float2 t = frac(p + d * (float)i);
        a += t;
        b += t * (float)(i + 1);
    }
    return (q.z > 0.5) ? float4(a, a) : float4(b, b);
}
'''
VECTORS = [((0.25, 0.5), (0.5, 0.75, 1.0)), ((1.75, 2.125), (0.375, -1.25, 0.0)),
           ((-0.625, 3.5), (2.5, 0.125, 1.0)), ((0.0, 0.0), (-0.75, 1.5, 0.0))]


def taps_expected(p, q):
    a, b = [0.0, 0.0], [0.0, 0.0]
    for i in range(12):
        for k in range(2):
            v = p[k] + q[k] * 0.25 * i
            t = v - math.floor(v)
            a[k] += t
            b[k] += t * (i + 1)
    return [a[0], a[1], a[0], a[1]] if q[2] > 0.5 else [b[0], b[1], b[0], b[1]]


def compile_blob(compiler, tmp, name, source, level):
    dst = Path(tmp) / (name + level + '.bin')
    run = subprocess.run([compiler, '-p', 'sce_fp_rsx'] + ([level] if level else []) +
                         ['--emit-container', str(dst), str(source)],
                         capture_output=True, text=True, timeout=120)
    if run.returncode != 0 or not dst.exists():
        return None, (run.stdout + run.stderr).strip()[-200:]
    return dst.read_bytes(), ''


def registers(blob):
    return blob[struct.unpack_from('>I', blob, 20)[0] + 18]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('compiler')
    args = parser.parse_args()
    failures, tests = [], 0
    with tempfile.TemporaryDirectory(prefix='fp-lowered-order-') as tmp:
        taps = Path(tmp) / 'taps.cg'
        taps.write_text(TAPS)
        for level in ('', '-O4'):
            name = 'default' if not level else level
            tests += 1
            blob, why = compile_blob(args.compiler, tmp, 'taps', taps, level)
            if blob is None:
                failures.append('taps %s refused: %s' % (name, why))
            else:
                if registers(blob) > 6:
                    failures.append('taps %s: %d registers, want at most 6' % (name, registers(blob)))
                for p, q in VECTORS:
                    want = taps_expected(p, q)
                    got = list(fp_eval.evaluate(blob, {'TEX0': [p[0], p[1], 0.0, 1.0],
                                                       'TEX1': [q[0], q[1], q[2], 1.0]}))
                    if got != want:
                        failures.append('taps %s: p=%s q=%s got %s want %s' % (name, p, q, got, want))
                        break
            tests += 1
            blob, why = compile_blob(args.compiler, tmp, 'blur', BLUR, level)
            if blob is None:
                failures.append('blur %s refused: %s' % (name, why))
            elif registers(blob) > 8:
                failures.append('blur %s: %d registers, want at most 8' % (name, registers(blob)))
    for f in failures:
        print('FAIL ' + f)
    print('fp-lowered-order: %d tests, %d failures' % (tests, len(failures)))
    raise SystemExit(1 if failures else 0)


if __name__ == '__main__':
    main()
