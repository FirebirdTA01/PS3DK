#!/usr/bin/env python3
"""equal_matrix_rows_check.py COMPILER: dot products of mul(M, v) by the rows of M."""
import os
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fp_sources as F   # noqa: E402

DOT = {2: 0x38, 3: 0x05, 4: 0x06}
# name, matrix, its rows as values, width, lane masks of the dot products
CASES = [
    ('four equal', 'float4x3(a, a, a, a)', 3, [0xF]),
    ('two pairs', 'float4x3(a, b, a, b)', 3, [0x5, 0xA]),
    ('one differs', 'float4x3(a, a, b, a)', 3, [0x4, 0xB]),
    ('all differ', 'float4x3(a, b, c, d)', 3, [0x1, 0x2, 0x4, 0x8]),
    ('swizzle differs', 'float4x3(a, a.yzx, a, a.yzx)', 3, [0x5, 0xA]),
    ('sign differs', 'float4x3(a, -a, a, -a)', 3, [0x5, 0xA]),
    ('three rows', 'float3x3(a, a, b)', 3, [0x3, 0x4]),
    ('four wide', 'float4x4(p, p, q, q)', 4, [0x3, 0xC]),
]


def source(matrix, width):
    rows = int(matrix[5])
    result = 'r' if rows == 4 else 'float4(r, 1)'
    return '''float4 main(float4 t0 : TEXCOORD0, float4 t1 : TEXCOORD1, float4 t2 : TEXCOORD2,
            uniform float%d v, uniform sampler2D s) : COLOR
{
    float4 p = tex2D(s, t0.xy), q = tex2D(s, t1.xy);
    float3 a = p.xyz, b = q.xyz, c = tex2D(s, t2.xy).xyz, d = tex2D(s, t0.zw).xyz;
    float%d r = mul(%s, v);
    return %s;
}
''' % (width, rows, matrix, result)


def dots(compiler, work, text, width):
    path, out = os.path.join(work, 'case.fcg'), os.path.join(work, 'case.fpo')
    with open(path, 'w', encoding='ascii') as f:
        f.write(text)
    if os.path.exists(out):
        os.remove(out)
    subprocess.run([compiler, '-p', 'sce_fp_rsx', '--emit-container', out, path], check=True,
                   stdout=subprocess.DEVNULL)
    with open(out, 'rb') as f:
        blob = f.read()
    return sorted((w[0] >> 9) & 0xF for w, _ in F.instructions(F.ucode_words(blob))
                  if (w[0] >> 24) & 0x3F == DOT[width])


VERTEX = '''float4 main(float4 position : POSITION, float4 index : BLENDINDICES, uniform float4x4 bones[8],
            uniform float4x4 view) : POSITION
{
    return mul(%s, position);
}
'''


def vertex_dots(compiler, work, matrix):
    """The lane masks of the dot products of a vertex program, results and temporaries."""
    path, out = os.path.join(work, 'case.vcg'), os.path.join(work, 'case.vpo')
    with open(path, 'w', encoding='ascii') as f:
        f.write(VERTEX % matrix)
    subprocess.run([compiler, '-p', 'sce_vp_rsx', '--emit-container', out, path], check=True,
                   stdout=subprocess.DEVNULL)
    with open(out, 'rb') as f:
        blob = f.read()
    size, at = struct.unpack_from('>II', blob, 24)
    words = struct.unpack_from('>%dI' % (size // 4), blob, at)
    return [(words[i + 3] >> 13) & 0xF for i in range(0, len(words), 4)
            if (words[i + 1] >> 22) & 0x1F in (5, 6, 7)]


def main(compiler):
    failed = 0
    with tempfile.TemporaryDirectory() as work:
        for name, matrix, width, want in CASES:
            got = dots(compiler, work, source(matrix, width), width)
            lanes = 0
            for mask in got:
                failed += bool(lanes & mask)
                lanes |= mask
            good = len(got) == len(want) and sorted(bin(m).count('1') for m in got) == \
                sorted(bin(m).count('1') for m in want)
            failed += not good
            print('%s %s: %s' % ('ok  ' if good else 'FAIL', name, [hex(m) for m in got]))
        # Rows of a vertex program, also read through the address register:
        # every dot product writes one lane, and all four are written.
        for matrix in ('view', 'bones[index.x]', 'bones[3]'):
            got = vertex_dots(compiler, work, matrix)
            good = sorted(got) == [1, 2, 4, 8]
            failed += not good
            print('%s vertex, %s: %s' % ('ok  ' if good else 'FAIL', matrix, [hex(m) for m in got]))
    if failed:
        sys.exit('equal-matrix-rows: FAIL')
    print('equal-matrix-rows: PASS')


if __name__ == '__main__':
    main(sys.argv[1])
