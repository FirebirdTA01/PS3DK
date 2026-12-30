#!/usr/bin/env python3
"""What the mixer of samples/audio/hello-spu-vag has to give, written from its
definition and not from its code: a voice is a list of input samples and a
position that grows by its step.

    hello-spu-vag-model.py DIR      writes NAME.txt, its sounds and NAME.raw

A line of NAME.txt is `sound ID FILE`, `blocks N`, `master BLOCK FROM TO`,
`voice BLOCK V SOUND STEP LEFT RIGHT`, `gain BLOCK V LEFT RIGHT` or
`off BLOCK V`.  NAME.raw holds 256 left and 256 right floats per block.
"""
import random
import struct
import sys
from pathlib import Path

FILTERS = [(0, 0), (60, 0), (115, -52), (98, -55), (122, -60)]
FULL = 16384


def clip(v):
    return max(-32768, min(32767, v))


class Sound:
    """`count` blocks; loop_start None: no loop.  make(i) gives filter, shift and 28 nibbles."""
    def __init__(self, count, loop_start, make):
        self.count, self.loop_start = count, loop_start
        self.blocks = [make(i) for i in range(count)]
        self.cache, self.hist, self.at = [], (0, 0), 0

    def file(self):
        out = bytearray(16)
        for i, (filt, shift, nibbles) in enumerate(self.blocks):
            flags = 4 if i == self.loop_start else 0
            if i == self.count - 1:
                flags |= 1 if self.loop_start is None else 3
            out += bytes([filt << 4 | shift, flags])
            out += bytes((nibbles[n] & 15) | (nibbles[n + 1] & 15) << 4 for n in range(0, 28, 2))
        return b'VAGp' + struct.pack('>III', 0x20, 0, len(out)) + struct.pack('>I', 48000) + bytes(28) + out

    def sample(self, n):
        """Input sample n: on through the loop, 0 behind the end."""
        while n >= len(self.cache):
            if self.at == self.count:
                if self.loop_start is None:
                    return 0
                self.at = self.loop_start
            filt, shift, nibbles = self.blocks[self.at]
            self.at += 1
            a, b = FILTERS[filt]
            for nibble in nibbles:
                new, old = self.hist
                v = clip(nibble * 2 ** (12 - shift) + (new * a + old * b + 32) // 64)
                self.cache.append(v)
                self.hist = (v, new)
        return self.cache[n]

    def ended(self, n):
        return self.loop_start is None and n >= self.count * 28


def expected(sounds, blocks, events, masters):
    out, playing = bytearray(), {}
    for block in range(blocks):
        for event in events.get(block, []):
            if event[0] == 'voice':
                _, v, sound, step, left, right = event
                playing[v] = [sounds[sound], 0, step, left, right]
            elif event[0] == 'gain':
                playing[event[1]][3:5] = event[2:4]
            else:
                playing.pop(event[1], None)
        left_sum, right_sum = [0] * 256, [0] * 256
        for voice in playing.values():
            sound, done, step, left, right = voice
            for i in range(256):
                place = (done + i) * step
                n, f = place >> 16, (place & 65535) >> 2
                if sound.ended(n):
                    break
                s = (sound.sample(n) * (FULL - f) + sound.sample(n + 1) * f + 8192) >> 14
                left_sum[i] += (s * left + 8192) >> 14
                right_sum[i] += (s * right + 8192) >> 14
            voice[1] += 256
        first, last = masters.get(block, (FULL, FULL))
        for total in (left_sum, right_sum):
            for i, v in enumerate(total):
                master = first + ((last - first) * i >> 8)
                out += struct.pack('<f', ((clip(v) * master + 8192) >> 14) / 32768)
    return out


def write(where, name, sounds, blocks, events, masters=None):
    masters = masters or {}
    lines = [f'blocks {blocks}']
    for key, sound in sounds.items():
        (where / f'{name}-{key}.vag').write_bytes(sound.file())
        lines.append(f'sound {key} {name}-{key}.vag')
    for block, (first, last) in sorted(masters.items()):
        lines.append(f'master {block} {first} {last}')
    for block in sorted(events):
        lines += [' '.join(map(str, (e[0], block) + e[1:])) for e in events[block]]
    (where / f'{name}.txt').write_text('\n'.join(lines) + '\n', newline='\n')
    (where / f'{name}.raw').write_bytes(expected(sounds, blocks, events, masters))


def step(rate):
    return (rate * 65536 + 24000) // 48000


def main(where):
    where = Path(where)
    rng = random.Random(28)

    def noise(_):
        return rng.randrange(5), rng.randrange(3, 13), [rng.randrange(-8, 8) for _ in range(28)]

    def constant(nibble):
        return lambda _: (1, 0, [nibble] * 28)      # runs into the clip of the decoder

    rates = [48000, 44100, 32000, 22050, 96000]
    # Every rate, alone in its own direction, for longer than both buffers of a voice.
    write(where, 'rates', {i: Sound(150, 20, noise) for i in range(5)}, 16,
          {0: [('voice', i, i, step(r), 3000 + i, 3000 - i) for i, r in enumerate(rates)]})
    # One voice at full gain and rate is the decoded sound itself, from sample 0.
    write(where, 'plain', {0: Sound(40, None, noise)}, 6, {0: [('voice', 0, 0, 65536, FULL, 0)]})
    # Loops around the size of a buffer (32 blocks), and of one block.
    loops = [(1, 0), (31, 0), (32, 0), (33, 0), (9, 8), (40, 8), (70, 5), (64, 0)]
    write(where, 'loops', {i: Sound(c, s, noise) for i, (c, s) in enumerate(loops)}, 14,
          {0: [('voice', i, i, step(96000 if i % 2 else 44100), 2000, 1500) for i in range(len(loops))]})
    # Ends inside a block, at the size of a buffer, and a voice that starts again.
    counts = [1, 7, 9, 10, 31, 32, 33, 64]
    write(where, 'ends', {i: Sound(c, None, noise) for i, c in enumerate(counts)}, 12,
          {0: [('voice', i, i, step(rates[i % 5]), 2500, 2500) for i in range(len(counts))],
           3: [('voice', 0, 1, step(48000), 4000, 1000)],
           7: [('voice', 1, 4, step(96000), 1000, 4000), ('off', 5)]})
    write(where, 'silent', {}, 3, {})
    # 64 voices that all begin in one block; then gains, ends and new starts.
    many = {i: Sound(20 + 9 * i, i if i % 3 else None, noise) for i in range(8)}
    events = {0: [('voice', v, v % 8, step(rates[v % 5]), rng.randrange(900), rng.randrange(900)) for v in range(64)]}
    events[5] = [('gain', v, 300, 700) for v in range(0, 64, 5)] + [('off', v) for v in range(1, 64, 9)]
    # New starts in blocks that follow each other: the old transfers are still open.
    for block in (6, 7, 8):
        events[block] = [('voice', v, (v + block) % 8, step(rates[block % 5]), 500, 400) for v in range(3, 64, 7)]
    write(where, 'many', many, 11, events, {9: (FULL, 0), 10: (0, 0)})
    # The sum far beyond 16 bits, on both sides, under each kind of master gain.
    for name, nibble in (('loud', 7), ('low', -8)):
        write(where, name, {0: Sound(3, 1, constant(nibble))}, 5,
              {0: [('voice', v, 0, 65536, FULL, FULL if v % 2 else 0) for v in range(64)]},
              {1: (8192, 8192), 2: (FULL, 0), 3: (0, FULL), 4: (1, 1)})


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    main(sys.argv[1])
