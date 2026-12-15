"""Every operand of a fragment texture fetch has its value (texture-operands).

TXB (tex2Dbias) had no second operand: the field kept its default, R0.xyzw, and
the hardware took the bias from R0.x.  tex2D(s, uv, dx, dy) was a plain TEX, its
derivatives computed and read by nothing.  Measured on the established compiler:
TXB and TXL read the bias or the level from lane x of source 2 (f[TEX1].w), TXD
reads the derivatives from lanes xy of sources 2 and 3.

A fetch itself is not evaluated.  The program is cut at the fetch, the fetch
becomes a MOV of one of its operands, and the result is the operand's value.  A
lane nothing has written is an error there, so a default operand cannot pass.
DDX and DDY of a varying read the slopes supplied for it.

usage: texture_operands_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import fp_eval
from fp_sources import INPUT, instructions, source, ucode_words

TEX, TXP, TXD, TXL, TXB, DDX, DDY = 0x17, 0x18, 0x19, 0x2F, 0x31, 0x15, 0x16
FETCHES = (TEX, TXP, TXD, TXL, TXB)
T, B = [0.25, -0.75, 1.5, -2.0], [-1.25, 2.5, 4.75, -5.5]
SLOPE_X, SLOPE_Y = [0.125, -0.5, 0.0, 3.0], [-0.0625, 0.375, 1.0, -7.0]
Q = [0.5, -3.25, 1.75, -0.375]
INPUTS = {'TEX0': T, 'TEX1': B, 'TEX5': [99.0] * 4, 'TEX6': SLOPE_X, 'TEX7': SLOPE_Y}
HEAD = ('uniform sampler2D s : TEXUNIT0; uniform sampler2D s1 : TEXUNIT1; '
        'float4 main(float4 t : TEXCOORD0, float4 b : TEXCOORD1) : COLOR { %s }')

COMPUTED = 'float4 u; u.x = t.x * b.x; u.y = dot(t, b); u.z = 0; u.w = t.w * b.z + 1; '
DOT = sum(x * y for x, y in zip(T, B))
AT = [T[0] * B[0], DOT]
W = T[3] * B[2] + 1


def level(body, op, coord, last):
    return body, [(op, 0, [coord, [last]])]


def gradient(body, coord, dx, dy):
    return body, [(TXD, 0, [coord, dx, dy])]


ROWS = {   # name: (body, [(opcode, unit, [value of each operand])])
    # the 13 forms of the mip level probe
    'lod_0': level('return tex2Dlod(s, float4(t.xy, 0, 0));', TXL, T[:2], 0),
    'lod_3': level('return tex2Dlod(s, float4(t.xy, 0, 3));', TXL, T[:2], 3),
    'lod_6': level('return tex2Dlod(s, float4(t.xy, 0, 6));', TXL, T[:2], 6),
    'bias_0': level('return tex2Dbias(s, float4(t.xy, 0, 0));', TXB, T[:2], 0),
    'lod_b': level('return tex2Dlod(s, b);', TXL, B[:2], B[3]),
    'lod_yzwx': level('return tex2Dlod(s, b.yzwx);', TXL, B[1:3], B[0]),
    'lod_wzyx': level('return tex2Dlod(s, b.wzyx);', TXL, [B[3], B[2]], B[0]),
    'lod_ctor_z': level('return tex2Dlod(s, float4(t.xy, 0, b.z));', TXL, T[:2], B[2]),
    'bias_b': level('return tex2Dbias(s, b);', TXB, B[:2], B[3]),
    'bias_b_r0': level('float4 r = 3; r.xy += t.xy; return tex2Dbias(s, b) + r;', TXB, B[:2], B[3]),
    'bias_yzwx': level('return tex2Dbias(s, b.yzwx);', TXB, B[1:3], B[0]),
    'bias_wzyx': level('return tex2Dbias(s, b.wzyx);', TXB, [B[3], B[2]], B[0]),
    'bias_ctor_z': level('return tex2Dbias(s, float4(t.xy, 0, b.z));', TXB, T[:2], B[2]),
    # other sources of the bias
    'bias_negated': level('return tex2Dbias(s, -b);', TXB, [-B[0], -B[1]], -B[3]),
    'bias_computed': level(COMPUTED + 'return tex2Dbias(s, u);', TXB, AT, W),
    'bias_one_lane': level(COMPUTED + 'return tex2Dbias(s, u).xxxx;', TXB, AT, W),
    'lod_one_lane': level(COMPUTED + 'return tex2Dlod(s, u).yyyy;', TXL, AT, W),
    'bias_half': level('half4 u = b; return tex2Dbias(s, u);', TXB, B[:2], B[3]),
    'bias_half_result': level('half4 h = tex2Dbias(s, b); return h;', TXB, B[:2], B[3]),
    'bias_constant': level('return tex2Dbias(s, float4(0.5, -3.25, 1.75, -0.375));', TXB, Q[:2], Q[3]),
    'bias_two': ('return tex2Dbias(s, b) + tex2Dbias(s1, t.wzyx);',
                 [(TXB, 0, [B[:2], [B[3]]]), (TXB, 1, [[T[3], T[2]], [T[0]]])]),
    # the derivatives
    'grad_screen': gradient('return tex2D(s, t.xy, ddx(t.xy), ddy(t.xy));', T[:2], SLOPE_X[:2], SLOPE_Y[:2]),
    'grad_scaled': gradient('return tex2D(s, t.xy, ddx(t.xy) * 4, ddy(t.xy) * -0.5);', T[:2],
                            [4 * v for v in SLOPE_X[:2]], [-0.5 * v for v in SLOPE_Y[:2]]),
    'grad_varying': gradient('return tex2D(s, t.xy, b.xy, b.zw);', T[:2], B[:2], B[2:]),
    'grad_same_varying': gradient('return tex2D(s, t.xy, t.zw, t.wz);', T[:2], T[2:], [T[3], T[2]]),
    'grad_one_value': gradient('return tex2D(s, t.xy, b.yx, b.yx);', T[:2], [B[1], B[0]], [B[1], B[0]]),
    'grad_literal': gradient('return tex2D(s, t.xy, float2(0.25, -1.5), float2(3, 0.5));', T[:2], [0.25, -1.5], [3, 0.5]),
    'grad_all_literal': gradient('return tex2D(s, float2(0.75, -2), float2(0.25, -1.5), float2(3, 0.5));',
                                 [0.75, -2], [0.25, -1.5], [3, 0.5]),
    'grad_literal_x': gradient('return tex2D(s, t.xy, float2(0.25, -1.5), b.wx);', T[:2], [0.25, -1.5], [B[3], B[0]]),
    'grad_literal_at': gradient('return tex2D(s, float2(0.75, -2), t.xy, b.xy);', [0.75, -2], T[:2], B[:2]),
    'grad_negated': gradient('return tex2D(s, -t.yx, -b.yx, b.wz * 2);', [-T[1], -T[0]], [-B[1], -B[0]],
                             [2 * B[3], 2 * B[2]]),
    'grad_absolute': gradient('return tex2D(s, t.xy, abs(b.xy), b.zw);', T[:2], [abs(v) for v in B[:2]], B[2:]),
    'grad_computed': gradient(COMPUTED + 'return tex2D(s, u.xy, u.wy, u.yw);', AT, [W, DOT], [DOT, W]),
    'grad_one_lane': gradient(COMPUTED + 'return tex2D(s, u.xy, u.wy, b.xy).zzzz;', AT, [W, DOT], B[:2]),
    'grad_half': gradient('half2 d = b.xy; return tex2D(s, t.xy, d, d);', T[:2], B[:2], B[:2]),
    'grad_two': ('return tex2D(s, t.xy, b.xy, b.zw) + tex2D(s1, t.zw, b.zw, b.xy);',
                 [(TXD, 0, [T[:2], B[:2], B[2:]]), (TXD, 1, [T[2:], B[2:], B[:2]])]),
    'plain': ('return tex2D(s, b.zw);', [(TEX, 0, [B[2:]])]),
}

VERTEX = ('%s void main(float4 p : POSITION, float4 t : TEXCOORD0, float4 b : TEXCOORD1, uniform sampler2D s, '
          'out float4 o : POSITION, out float4 c : COLOR) { o = p; c = %s; }')
GRADIENT = 'tex2D(s, t.xy, b.xy, b.zw)'
UNCALLED = 'float4 f(uniform sampler2D s, float4 t, float4 b) { return %s; }' % GRADIENT


def build(compiler, work, profile, text):
    src, out = work / 'o.cg', work / 'o.bin'
    src.write_text(text, encoding='utf-8')
    out.unlink(missing_ok=True)
    p = subprocess.run([compiler, '-p', profile, '--emit-container', str(out), str(src)],
                       capture_output=True, text=True, timeout=60)
    assert p.returncode == 0 and out.exists(), 'refused: ' + p.stderr.strip()[-300:]
    return out.read_bytes(), p.stderr


def words_of(blob):
    """The program as [instruction or constant words], slopes supplied for DDX and DDY."""
    program = []
    for w, const in instructions(ucode_words(blob)):
        w, opc = list(w), (w[0] >> 24) & 63
        if opc in (DDX, DDY):
            assert source(w, 1)['type'] == INPUT and (w[0] >> 13) & 15 == 4, 'a slope of something else than TEX0'
            w[0] = w[0] & ~(0x3F << 24 | 0xF << 13) | fp_eval.MOV << 24 | (0xA if opc == DDX else 0xB) << 13
        program.append((w, opc, const is not None))
    return program


def operand(raw, program, index, slot, lanes):
    """The value of one operand of the fetch at `index`."""
    words, at = [], 0
    for n, (w, opc, const) in enumerate(program):
        block = raw[at + 4:at + 8] if const else []
        at += 4 + len(block)
        if n < index:
            if opc in FETCHES:   # its result is no value an operand may read
                w, block = [w[0] & ~(0x3F << 24 | 0xF << 13) | fp_eval.MOV << 24 | 9 << 13, 7 << 18 | 0xE4 << 21 | 0xE4 << 9 | INPUT,
                            0xE4 << 9, 0xE4 << 9], []
            words += w + block
            continue
        s = source(w, slot)
        assert not s['abs'], 'an absolute operand is not modelled'
        mov = [1 | ((1 << lanes) - 1) << 9 | w[0] & 0xF << 13 | fp_eval.MOV << 24,
               w[slot] & 0x3FFFF | 7 << 18 | 0xE4 << 21, 0xE4 << 9, 0xE4 << 9]
        return fp_eval.evaluate(fp_eval._container(words + mov + block), INPUTS, out_lanes=tuple(range(lanes)))


def judge(blob, wanted):
    raw, program = list(ucode_words(blob)), words_of(blob)
    found = {}
    for n, (w, opc, _) in enumerate(program):
        if opc in FETCHES:
            found[(w[0] >> 17) & 15] = (n, opc)
    assert len(found) == len(wanted) == sum(p[1] in FETCHES for p in program), 'the number of fetches is wrong'
    for opc, unit, values in wanted:
        n, got = found[unit]
        assert got == opc, 'unit %d: opcode %#x, expected %#x' % (unit, got, opc)
        for slot, want in enumerate(values, 1):
            value = operand(raw, program, n, slot, len(want))
            assert value == [float(v) for v in want], 'unit %d operand %d is %s, expected %s' % (unit, slot, value, want)
        if opc == TXD:
            assert all(source(program[n][0], s)['type'] != INPUT for s in (2, 3)), 'a derivative is read from a varying'


def rejects(blob, wanted):
    try:
        judge(blob, wanted)
    except (AssertionError, fp_eval.Unmodelled):
        return True
    return False


def controls():
    """Hand-encoded programs: the judge takes the right one and no mutant."""
    src, ins, pack = fp_eval._src, fp_eval._ins, fp_eval._container
    want = [(TXB, 0, [B[:2], [B[3]]])]
    txb = lambda *last: pack(ins(TXB, 0, 15, [src(INPUT), *last], sel=5, end=1))
    assert not rejects(txb(src(INPUT, swz=0xFF)), want)
    for mutant in (txb(), txb(src(INPUT)), txb(src(INPUT, swz=0xFF, neg=1)),
                   pack(ins(fp_eval.MOV, 0, 15, [src(INPUT)], sel=4) + ins(TXB, 0, 15, [src(INPUT)], sel=5, end=1)),
                   pack(ins(TEX, 0, 15, [src(INPUT)], sel=5, end=1))):
        assert rejects(mutant, want)


def main():
    compiler, failed = sys.argv[1], []
    controls()
    with tempfile.TemporaryDirectory(prefix='ps3dk-texture-operands-') as temp:
        work = Path(temp)

        def check(name, test):
            try:
                test()
                print('PASS:', name, flush=True)
            except (AssertionError, fp_eval.Unmodelled) as e:
                failed.append(name)
                print('FAIL: %s: %s' % (name, e), flush=True)

        def fragment(body, wanted):
            blob, log = build(compiler, work, 'sce_fp_rsx', HEAD % body)
            judge(blob, wanted)
            assert 'C1115' not in log, log

        def vertex(helper, value, refused):
            src, out = work / 'v.cg', work / 'v.bin'
            src.write_text(VERTEX % (helper, value), encoding='utf-8')
            out.unlink(missing_ok=True)
            p = subprocess.run([compiler, '-p', 'sce_vp_rsx', '--emit-container', str(out), str(src)],
                               capture_output=True, text=True, timeout=60)
            log = p.stdout + p.stderr
            assert (p.returncode, out.exists(), log.count('error: C1115')) == ((1, False, 1) if refused else (0, True, 0)), log

        for name, (body, wanted) in ROWS.items():
            check(name, lambda: fragment(body, wanted))
        # A vertex fetch has no derivatives: the call is refused where it is used.
        check('vertex_gradient', lambda: vertex('', GRADIENT, True))
        check('vertex_gradient_helper', lambda: vertex(UNCALLED, 'f(s, t, b)', True))
        check('vertex_gradient_uncalled', lambda: vertex(UNCALLED, 'tex2D(s, t.xy)', False))
    if failed:
        sys.exit('texture-operands: %d of %d FAILED' % (len(failed), len(ROWS) + 3))
    print('texture-operands: PASS')


if __name__ == '__main__':
    main()
