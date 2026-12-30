#!/usr/bin/env python3
"""Data steps of hello-ppu-vag-test.sh.

damage GOOD.vag DIR            writes one damaged file per kind, prints "name<TAB>expected reason"
join PLAYED.raw IDEAL.wav LOOP_START LOOP_END LABEL
                               compares what is played with the tune written out without a loop
"""
import struct
import sys
from pathlib import Path

NEAR = 112      # samples on each side of a join: four blocks


def damage(good, out):
    data = Path(good).read_bytes()
    out = Path(out)
    last = max(p for p in range(0x40, len(data), 16) if data[p + 1] & 1)
    start = next(p for p in range(0x40, len(data), 16) if data[p + 1] & 4)

    def put(at, *values):
        b = bytearray(data)
        b[at:at + len(values)] = bytes(values)
        return bytes(b)

    size = struct.unpack('>I', data[0x0c:0x10])[0]
    cases = [
        ('empty', b'', 'shorter than its header'),
        ('cut-in-header', data[:0x2f], 'shorter than its header'),
        ('header-only', data[:0x30], 'size field'),
        ('cut-in-block', data[:-5], 'size field'),
        ('size-too-large', put(0x0c, *struct.pack('>I', size + 16)), 'size field'),
        ('size-huge', put(0x0c, 0xff, 0xff, 0xff, 0xf0), 'size field'),
        ('size-not-blocks', put(0x0c, *struct.pack('>I', size - 3)), 'size field'),
        ('size-zero', put(0x0c, 0, 0, 0, 0), 'size field'),
        ('no-sound', put(0x0c, 0, 0, 0, 16), 'no sound'),
        ('not-vag', b'RIFF' + data[4:], 'not a VAG file'),
        ('rate-zero', put(0x10, 0, 0, 0, 0), 'sample rate'),
        ('filter-5', put(0x50, 0x50 | (data[0x50] & 15)), 'filter'),
        ('filter-in-last-block', put(last, 0xf0 | (data[last] & 15)), 'filter'),
        ('shift-13', put(0x50, (data[0x50] & 0xf0) | 13), 'shift'),
        ('no-end', put(last + 1, data[last + 1] & ~1), 'no end'),
        ('loop-without-start', put(start + 1, data[start + 1] & ~4), 'loop start'),
    ]
    for name, content, why in cases:
        (out / f'{name}.vag').write_bytes(content)
        print(f'{name}\t{why}')


def samples(raw):
    return struct.unpack(f'<{len(raw) // 2}h', raw)


def join(played, ideal, start, end, label):
    played = samples(Path(played).read_bytes())
    wav = Path(ideal).read_bytes()
    if wav[36:40] != b'data':
        sys.exit('the written-out tune must be a plain WAV')
    ideal = samples(wav[44:])
    start, end = int(start), int(end)
    joins = list(range(end, len(played) - NEAR, end - start))
    if len(joins) < 2 or len(ideal) < len(played):
        sys.exit(f'too little sound for two joins: played {len(played)}, written out {len(ideal)}')
    error = [abs(a - b) for a, b in zip(played, ideal)]
    step = [0] + [abs(b - a) for a, b in zip(played, played[1:])]
    near = [i for j in joins for i in range(j - NEAR, j + NEAR)]
    first = range(1, end - NEAR)        # the first pass, without its end
    at, away = max(error[i] for i in near), max(error[i] for i in first)
    step_at, step_away = max(step[i] for i in near), max(step[i] for i in first)
    good = at <= away and step_at <= step_away
    print(f'{label}: joins={len(joins)} error at join={at} elsewhere={away} '
          f'step at join={step_at} elsewhere={step_away} {"smooth" if good else "CLICK"}')
    sys.exit(0 if good else 1)


if __name__ == '__main__':
    {'damage': damage, 'join': join}[sys.argv[1]](*sys.argv[2:])
