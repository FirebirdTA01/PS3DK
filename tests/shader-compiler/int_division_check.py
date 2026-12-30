"""An int quotient is whole, and so is the remainder (int-division).

`x / z` and `x % z` on ints were computed on floats, with exit 0 and no
diagnostic; the vertex profile refused `%`.  Each program is compiled, EXECUTED
and compared with the value computed here: the quotient is cut toward zero and
the remainder has the sign of the first operand, as in C.

usage: int_division_check.py <rsx-cg-compiler>
"""
from pathlib import Path
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
from integer_conversion_check import FP, VP, check, compile_shader, run


def quotient(x, z):
    return (abs(x) // abs(z)) * (1 if (x < 0) == (z < 0) else -1)


def remainder(x, z):
    return x - z * quotient(x, z)


X = 'int x = t.x; int z = t.y; '
DIVISIONS = {
    'quotient': (X + 'c = x / z;', quotient),
    'remainder': (X + 'c = x % z;', remainder),
    'compound_quotient': (X + 'x /= z; c = x;', quotient),
    'compound_remainder': (X + 'x %= z; c = x;', remainder),
    'vector_quotient': ('int2 x = t.xx; int2 z = t.yy; c = (x / z).xyxy;', quotient),
    'both': (X + 'c = x / z * 1000 + x % z;', lambda x, z: quotient(x, z) * 1000 + remainder(x, z)),
}
LITERALS = (2, 3, -3, 7, 10, 41, 47, 64)
# A remainder by a power of two whose sign nobody sees may use a floor; one
# whose sign is seen may not.
PARITY = {
    'zero_test': ('int x = t.x; c = x % 2 == 0 ? 1 : 2;', lambda x, z: 1 if x % 2 == 0 else 2),
    'nested_zero_test': (X + 'c = (x + z % 2) % 2 == 0 ? 1 : 2;', lambda x, z: 1 if (x + z) % 2 == 0 else 2),
    'one_test': ('int x = t.x; c = x % 2 == 1 ? 1 : 2;', lambda x, z: 1 if remainder(x, 2) == 1 else 2),
    'seen': (X + 'c = (x + z % 4) % 4;', lambda x, z: remainder(x + remainder(z, 4), 4)),
}


def main():
    compiler = sys.argv[1]
    # Every small pair, and exact multiples, whose quotient comes out just
    # below the whole number when a rounded reciprocal is used.
    pairs = [(x, z) for x in range(-24, 25) for z in (-7, -5, -3, -2, -1, 1, 2, 3, 5, 7)]
    pairs += [(n * z + d, z) for z in range(1, 130) for n, d in ((1, 0), (-1, 0), (7, 0), (100, 0), (3, 1), (3, -1))]
    with tempfile.TemporaryDirectory(prefix='ps3dk-int-division-') as temp:
        work = Path(temp)
        for stage, form in (('fp', FP), ('vp', VP)):
            for name, (body, value) in {**DIVISIONS, **PARITY}.items():
                blob = compile_shader(compiler, work, stage, form % body)
                for x, z in pairs:
                    check(stage + '_' + name, run(stage, blob, [float(x), float(z), 0.0, 1.0], [1.0] * 4),
                          [value(x, z)] * 4, 'x=%d z=%d' % (x, z))
                print('PASS: %s_%s (%d pairs)' % (stage, name, len(pairs)), flush=True)
            for z in LITERALS:
                blob = compile_shader(compiler, work, stage, form % ('int x = t.x; c = float4(x / %d, x %% %d, 0, 1);' % (z, z)))
                for x in list(range(-50, 51)) + [n * z for n in (-999, -100, 100, 999, 4001)]:
                    check('%s_literal_%d' % (stage, z), run(stage, blob, [float(x), 0.0, 0.0, 1.0], [1.0] * 4),
                          [quotient(x, z), remainder(x, z), 0, 1], 'x=%d' % x)
                print('PASS: %s_literal_%d' % (stage, z), flush=True)

            # Two constant vectors are divided at compile time.
            for xs, zs in (((7, -7, 5, -5), (2, 2, 3, 3)), ((1, -1, 41, 0), (2, 2, 41, 5))):
                for width in (2, 3, 4):
                    x, z = ('int%d(%s)' % (width, ', '.join(map(str, v[:width]))) for v in (xs, zs))
                    want = [quotient(a, b) for a, b in zip(xs[:width], zs[:width])]
                    for form_name, body in (('quotient', 'int%d q = %s / %s; ' % (width, x, z)),
                                            ('compound', 'int%d q = %s; q /= %s; ' % (width, x, z))):
                        blob = compile_shader(compiler, work, stage, form % (body + 'c = q.%s;' % 'xyzw'[:width].ljust(4, 'x')))
                        check('%s_constant_vector_%s_%d' % (stage, form_name, width),
                              run(stage, blob, [0.0, 0.0, 0.0, 1.0], [1.0] * 4), want + [want[0]] * (4 - width),
                              '%s / %s' % (x, z))
            print('PASS: %s_constant_vectors' % stage, flush=True)

            # A float quotient is left alone.
            blob = compile_shader(compiler, work, stage, form % 'c = t.x / t.w;')
            check(stage + '_float_quotient', run(stage, blob, [7.0, 0, 0, 2.0], [1.0] * 4), [3.5] * 4, '7.0 / 2.0')
            print('PASS: %s_float_quotient' % stage, flush=True)
    print('int-division: PASS')


if __name__ == '__main__':
    main()
