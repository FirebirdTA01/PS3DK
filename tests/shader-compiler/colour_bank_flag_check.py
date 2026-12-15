"""The container says which register bank holds the fragment colour (colour-bank-flag).

`return float4(step(a, b), 0.5);` left the colour in R0 but the container said
H0: step compares into H0 first, and any half write to the colour register set
the flag.  The runtime then shows the bits of R0.xy.  The last write decides.
Each program is EXECUTED from the bank its container names.

usage: colour_bank_flag_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval

INPUTS = (([0.5, -1.25, 0.75, 1.5], [0.5, -0.5, 1.0, -2.0]), ([-0.375, 2.0, -4.0, 0.25], [1.5, 0.125, 3.0, 7.0]),
          ([0.0, 0.0, 5.0, -5.0], [-1.0, 2.0, -0.5, 0.5]), ([2.5, -0.75, -0.5, 3.0], [-2.25, -3.0, 0.5, -1.0]))


def compile_shader(compiler, work, stage, text):
    src, out = work / 's.cg', work / 's.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', 'sce_%s_rsx' % stage, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and out.exists(), '%s refused (rc=%d): %s' % (text, p.returncode, p.stderr.strip()[-300:])
    return out.read_bytes()


def check(name, got, want, a, b):
    assert all(x is not None and abs(x - y) <= 1e-3 * max(1.0, abs(y)) for x, y in zip(got, want)), \
        '%s: a=%s b=%s gives %s, the source says %s' % (name, a, b, got, want)


MAIN = 'float4 twice(float4 v) { return v * 2.0; } %s main(float4 a : TEXCOORD0, float4 b : TEXCOORD1) : COLOR { %s }'
step = lambda x, y: [float(q >= p) for p, q in zip(x, y)]
# name: (return type, body, value)
CASES = {
    'step3': ('float4', 'return float4(step(a.xyz, b.xyz), 0.5);', lambda a, b: step(a[:3], b[:3]) + [0.5]),
    'step3_input': ('float4', 'return float4(step(a.xyz, b.xyz), a.w);', lambda a, b: step(a[:3], b[:3]) + [a[3]]),
    'step3_last': ('float4', 'return float4(a.x, step(a.yzw, b.yzw));', lambda a, b: [a[0]] + step(a[1:], b[1:])),
    'step3_local': ('float4', 'float3 s = step(a.xyz, b.xyz); return float4(s, 0.5);', lambda a, b: step(a[:3], b[:3]) + [0.5]),
    'step3_components': ('float4', 'float3 s = step(a.xyz, b.xyz); return float4(s.x, s.y, s.z, 0.5);', lambda a, b: step(a[:3], b[:3]) + [0.5]),
    'step3_assigned': ('float4', 'float4 c; c.xyz = step(a.xyz, b.xyz); c.w = a.w; return c;', lambda a, b: step(a[:3], b[:3]) + [a[3]]),
    'step3_branch': ('float4', 'float4 c = b; if (a.x > 0.0) c = float4(step(a.xyz, b.xyz), 0.5); return c;',
                     lambda a, b: step(a[:3], b[:3]) + [0.5] if a[0] > 0 else b),
    'step4': ('float4', 'return step(a, b);', step),
    'step2_twice': ('float4', 'return float4(step(a.xy, b.xy), step(a.zw, b.zw));', step),
    'half_step3': ('half4', 'return half4(step(a.xyz, b.xyz), 0.5);', lambda a, b: step(a[:3], b[:3]) + [0.5]),
    'half_plain': ('half4', 'half4 c; c.xyz = a.xyz; c.w = b.x; return c;', lambda a, b: a[:3] + [b[0]]),
    # A half part that is moved, not computed, inside a full vector.
    'cast_result': ('float4', 'return float4((half3)a.xyz, b.x);', lambda a, b: a[:3] + [b[0]]),
    'cast_local': ('float4', 'float4 v = float4((half3)a.xyz, b.x); return v * 2.0;', lambda a, b: [2 * x for x in a[:3] + [b[0]]]),
    'cast_components': ('float4', 'half3 h = (half3)a.xyz; float4 v = float4(h.x, h.y, h.z, b.x); return v * 2.0;',
                        lambda a, b: [2 * x for x in a[:3] + [b[0]]]),
    'cast_half_entry': ('half4', 'return float4((half3)a.xyz, b.x);', lambda a, b: a[:3] + [b[0]]),
    'cast_half_scalar': ('float4', 'float4 v = float4((half3)a.xyz, (half)b.x); return v + b;', lambda a, b: [p + q for p, q in zip(a[:3] + [b[0]], b)]),
    'cast_literal': ('float4', 'half3 h = (half3)a.xyz; float4 v = float4(h, 1.0); return v * b;', lambda a, b: [p * q for p, q in zip(a[:3] + [1.0], b)]),
    'cast_argument': ('float4', 'return twice(float4((half3)a.xyz, b.x));', lambda a, b: [2 * x for x in a[:3] + [b[0]]]),
    'cast_loop': ('float4', 'float4 s = 0; for (int i = 0; i < 3; i++) { float4 v = float4((half3)a.xyz, b.x); s += v; } return s;',
                  lambda a, b: [3 * x for x in a[:3] + [b[0]]]),
    'cast_if': ('float4', 'float4 v = b; if (a.x > 0.0) v = float4((half3)a.xyz, b.x); return v * 2.0;',
                lambda a, b: [2 * x for x in (a[:3] + [b[0]] if a[0] > 0 else b)]),
    'cast_two': ('float4', 'return float4((half3)a.xyz, b.x) * float4((half3)b.xyz, a.x);', lambda a, b: [p * q for p, q in zip(a[:3] + [b[0]], b[:3] + [a[0]])]),
    'cast_dot': ('float4', 'float4 v = float4((half3)a.xyz, b.x); return dot(v, b);', lambda a, b: [sum(p * q for p, q in zip(a[:3] + [b[0]], b))] * 4),
    'cast_component_write': ('float4', 'float4 v = (half4)a; v.w = b.x; return v * 2.0;', lambda a, b: [2 * x for x in a[:3] + [b[0]]]),
    'cast_used_twice': ('float4', 'half3 h = (half3)a.xyz; float4 v = float4(h, b.x); return v * float4(h, 1.0);', lambda a, b: [x * x for x in a[:3]] + [b[0]]),
    'half_first': ('float4', 'return float4(b.x, (half3)a.xyz);', lambda a, b: [b[0]] + a[:3]),
    'half_computed': ('float4', 'half3 h = (half3)a.xyz * (half3)b.xyz; return float4(h, b.x);',
                      lambda a, b: [p * q for p, q in zip(a[:3], b[:3])] + [b[0]]),
    'half_and_full': ('float4', 'half2 h = a.xy; return float4(h, a.zw * b.zw);', lambda a, b: a[:2] + [a[2] * b[2], a[3] * b[3]]),
    'half_colour_mixed': ('half4', 'float3 f = a.xyz * b.xyz; return half4(f, b.x);',
                          lambda a, b: [p * q for p, q in zip(a[:3], b[:3])] + [b[0]]),
    'half_values': ('float4', 'return float4((half3)a.xyz, b.x);', lambda a, b: a[:3] + [b[0]]),
}


def main():
    with tempfile.TemporaryDirectory(prefix='ps3dk-colour-bank-flag-') as temp:
        for name, (kind, body, value) in CASES.items():
            blob = compile_shader(sys.argv[1], Path(temp), 'fp', MAIN % (kind, body))
            for a, b in INPUTS:
                check(name, fp_eval.evaluate(blob, {'TEX0': list(a), 'TEX1': list(b)}), value(a, b), a, b)
            print('PASS: ' + name, flush=True)
        # Two colour outputs, a half part in each.
        blob = compile_shader(sys.argv[1], Path(temp), 'fp',
            'void main(float4 a : TEXCOORD0, float4 b : TEXCOORD1, out float4 c : COLOR0, out float4 e : COLOR1) '
            '{ c = float4((half3)a.xyz, b.x); e = float4((half3)b.xyz, a.x); }')
        for a, b in INPUTS:
            for index, want in ((0, a[:3] + [b[0]]), (1, b[:3] + [a[0]])):
                check('two_targets %d' % index, fp_eval.evaluate(blob, {'TEX0': list(a), 'TEX1': list(b)}, color=index), want, a, b)
        print('PASS: two_targets', flush=True)
    print('colour-bank-flag: PASS')


if __name__ == '__main__':
    main()
