"""The product of two constant matrices is calculated by the compiler.

Each program is compared byte for byte with a twin that names the product
itself. The expected product is calculated here: every multiplication and
every addition rounded to float, first row of the right matrix to the last.

Not folded, the product stays in the program: a half matrix, a matrix from a
uniform, a product that is not finite, and a row with both +0 and -0.
"""
from pathlib import Path
import random
import struct
import subprocess
import sys
import tempfile

from uniform_container_check import check_container

PROFILES = (('sce_fp_rsx', 'COLOR', 'TEXCOORD0'), ('sce_vp_rsx', 'POSITION', 'POSITION'))


def require(ok, why):
    if not ok:
        raise AssertionError(why)


def f32(v):
    return struct.unpack('>f', struct.pack('>f', v))[0]


def product(a, b, rows, inner, cols):
    out = []
    for i in range(rows):
        for j in range(cols):
            total = f32(a[i * inner] * b[j])
            for k in range(1, inner):
                total = f32(total + f32(a[i * inner + k] * b[k * cols + j]))
            out.append(total)
    return out


def spell(values):
    return ','.join('%.9gf' % v if any(c in '%.9g' % v for c in '.e') else '%.9g.0f' % v for v in values)


def build(compiler, root, name, text, profile):
    src, dst = root / (name + '.cg'), root / (name + '.bin')
    src.write_text(text)
    p = subprocess.run([compiler, '-p', profile, '--emit-container', str(dst), str(src)],
                       capture_output=True, text=True, timeout=20)
    require(p.returncode == 0, f'{name}: compile exit {p.returncode}: {p.stderr}')
    blob = dst.read_bytes()
    require(not check_container(blob)['issues'], name + ': container finding')
    return blob


def program(semantics, declarations, matrix, rows, cols, left_vector):
    out, inp = semantics
    lanes = 'xyzw'
    expr = (f'mul(p.{lanes[:rows]},{matrix})' if left_vector else f'mul({matrix},p.{lanes[:cols]})')
    width = cols if left_vector else rows
    pad = {2: ',0,1', 3: ',1', 4: ''}[width]
    return f'float4 main(float4 p:{inp}):{out} {{ {declarations} return float4({expr}{pad}); }}'


def main(compiler):
    compiler = str(Path(compiler).resolve())
    rng = random.Random(1215)
    folded = kept = 0
    with tempfile.TemporaryDirectory(prefix='ps3dk-constant-matrix-product-') as temp:
        root = Path(temp)
        for base, rows, inner, cols in (('float', 2, 2, 2), ('float', 3, 3, 3), ('float', 4, 4, 4),
                                        ('float', 3, 2, 4), ('fixed', 3, 3, 3)):
            a = [f32(round(rng.uniform(-2, 2), 6)) for _ in range(rows * inner)]
            b = [f32(round(rng.uniform(-2, 2), 6)) for _ in range(inner * cols)]
            c = product(a, b, rows, inner, cols)
            ta, tb, tc = f'{base}{rows}x{inner}', f'{base}{inner}x{cols}', f'{base}{rows}x{cols}'
            pair = f'{ta} a={ta}({spell(a)}); {tb} b={tb}({spell(b)});'
            wrong = list(c)
            wrong[-1] = f32(wrong[-1] + 0.5)
            for profile, *semantics in PROFILES:
                for left_vector in (False, True):
                    name = f'{base}{rows}{inner}{cols}-{profile}-{int(left_vector)}'
                    make = lambda decl: program(semantics, decl, 'm', rows, cols, left_vector)
                    got = build(compiler, root, name, make(f'{pair} {tc} m=mul(a,b);'), profile)
                    twin = build(compiler, root, name + '-twin', make(f'{tc} m={tc}({spell(c)});'), profile)
                    other = build(compiler, root, name + '-wrong', make(f'{tc} m={tc}({spell(wrong)});'), profile)
                    require(got == twin, name + ': differs from the program that names the product')
                    require(got != other, name + ': a wrong product was not noticed')
                    folded += 1

        identity = '1.0f,0.0f,0.0f,1.0f'
        for label, declarations in (
                ('half', f'half2x2 a=half2x2(1.5f,2.0f,3.0f,4.0f); half2x2 b=half2x2({identity}); float2x2 m=mul(a,b);'),
                ('not-finite', f'float2x2 a=float2x2(1e30f,0.0f,0.0f,1e30f); float2x2 b=float2x2(1e30f,0.0f,0.0f,1e30f); float2x2 m=mul(a,b);'),
                ('both-zeros', 'float2x2 a=float2x2(1.0f,0.0f,1.0f,0.0f); float2x2 b=float2x2(0.0f,-0.0f,-1.0f,-1.0f); float2x2 m=mul(a,b);'),
                ('uniform', f'float2x2 a=float2x2(1.5f,2.0f,3.0f,4.0f); float2x2 m=mul(a,u);')):
            for profile, *semantics in PROFILES:
                text = program(semantics, declarations, 'm', 2, 2, False)
                plain = program(semantics, f'float2x2 m=float2x2({identity});', 'm', 2, 2, False)
                if label == 'uniform':
                    text = 'uniform float2x2 u; ' + text
                blob = build(compiler, root, f'{label}-{profile}', text, profile)
                base = build(compiler, root, f'{label}-{profile}-plain', plain, profile)
                require(len(blob) > len(base), f'{label} {profile}: the product is not in the program')
                kept += 1
    print(f'constant-matrix-product: PASS ({folded} twins with a wrong-product control each, {kept} products kept)')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('usage: constant_matrix_product_check.py <compiler>')
    try:
        main(sys.argv[1])
    except (AssertionError, subprocess.TimeoutExpired) as error:
        sys.exit('FAIL: ' + str(error))
