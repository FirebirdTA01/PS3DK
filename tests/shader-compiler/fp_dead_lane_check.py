"""A lane no instruction reads is not computed.

`(1.0 / s).y` of a float2 s, one lane of a float3 built from two dots, one
lane of a vector exp2: the established compiler keeps exactly one RCP, DP3
or EX2 for each - the lane the program reads - where a vector operation
lowered lane by lane used to keep every lane.  A product written to the
colour and then covered by later writes is not computed either.  The control
reads both lanes and keeps both RCPs.  Values are checked with fp_eval where
it models the opcodes (EX2 it does not, so that row is counted only).
"""
import collections
import subprocess
import sys
import tempfile
from pathlib import Path

from fp_eval import evaluate
from fp_sources import instructions, ucode_words

OPNAME = {0x1A: 'RCP', 0x05: 'DP3', 0x1C: 'EX2', 0x02: 'MUL'}
SAMPLES = ([0.5, -0.25, 1.5, 2.0], [-1.0, 0.75, 0.25, -0.5], [2.0, 3.0, -2.0, 0.125])


def f32(x):
    import struct
    return struct.unpack('<f', struct.pack('<f', x))[0]


ROWS = {   # name -> (body, opcode, count wanted, expected value or None)
    'rcp_dead_lane': ('float2 s = p.xy * 2 + 3; return float4(p.x, (1.0 / s).y, 0, 1);', 0x1A, 1,
                      lambda p: [p[0], f32(1 / f32(p[1] * 2 + 3)), 0, 1]),
    'dot_dead_lane': ('float3 d = float3(dot(p.xyz, p.xyz), dot(p.yzw, p.yzw), 1); return d.yyyy;', 0x05, 1,
                      lambda p: [f32(p[1] * p[1] + p[2] * p[2] + p[3] * p[3])] * 4),
    'ex2_dead_lane': ('float2 e = exp2(p.xy); return float4(e.y, 0, 0, 1);', 0x1C, 1, None),
    'covered_colour_write': ('float4 c = p * 0.5; c.xyz = p.zyx * 2; c.w = 1; return c;', 0x02, 1,
                             lambda p: [f32(p[2] * 2), f32(p[1] * 2), f32(p[0] * 2), 1]),
    'all_live_control': ('return float4(1.0 / (p.xy * 2 + 3), 0, 1);', 0x1A, 2,
                         lambda p: [f32(1 / f32(p[0] * 2 + 3)), f32(1 / f32(p[1] * 2 + 3)), 0, 1]),
}


def main():
    compiler = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory(prefix='fp-dead-lane-') as tmp:
        for name, (body, op, want, expected) in ROWS.items():
            src = Path(tmp) / (name + '.cg')
            dst = Path(tmp) / (name + '.fpo')
            src.write_text('float4 main(float4 p : TEXCOORD0) : COLOR { ' + body + ' }\n')
            run = subprocess.run([compiler, '-p', 'sce_fp_rsx', '-e', 'main', '--emit-container', str(dst), str(src)],
                                 capture_output=True, text=True, timeout=60)
            if run.returncode != 0 or not dst.is_file():
                print('FAIL %s: did not compile (exit %d) %s' % (name, run.returncode, run.stderr.strip()[:200]))
                failures += 1
                continue
            blob = dst.read_bytes()
            ops = collections.Counter((w[0] >> 24) & 0x3F for w, _ in instructions(ucode_words(blob)))
            why = None
            if ops[op] != want:
                why = '%d %s, want %d' % (ops[op], OPNAME[op], want)
            elif expected:
                for p in SAMPLES:
                    p = [f32(x) for x in p]
                    got = evaluate(blob, {'TEX0': p})
                    if got != expected(p):
                        why = 'value at %r: %r, want %r' % (p, got, expected(p))
                        break
            if why:
                print('FAIL %s: %s' % (name, why))
                failures += 1
            else:
                print('ok   %s' % name)
    print('fp-dead-lane: %s' % ('PASS' if not failures else '%d failure(s)' % failures))
    return 1 if failures else 0


if __name__ == '__main__':
    raise SystemExit(main())
