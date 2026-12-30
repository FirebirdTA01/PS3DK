#!/usr/bin/env python3
"""Writes the three sounds of this sample: 16 bit, mono, each a C at its own rate.

    make-sounds.py DIR      pad.wav, pluck.wav and bass.wav

Only whole numbers are used, so every computer writes the same bytes.  Pad and
bass repeat themselves exactly, and their loop starts four VAG blocks into the
sound: what sounds before the loop starts is what sounds before it ends, and
the jump back is not heard.  The pluck has no loop and ends in silence.
"""
import struct
import sys
from pathlib import Path

BLOCK = 28                      # samples in a VAG block


def sine(phase):
    """A sine as two parabolas: phase 0..65535 is one turn, the result -32768..32768."""
    x = phase if phase < 32768 else phase - 65536
    return x * (32768 - abs(x)) >> 13


def partials(n, length, table):
    """The sum of (cycles in `length` samples, loudness) at sample n."""
    return sum(sine(n * cycles * 65536 // length & 0xffff) * loudness for cycles, loudness in table) >> 15


def looped(blocks, table):
    length = blocks * BLOCK
    return [partials(n, length, table) for n in range(length + 4 * BLOCK)]


def pad():      # 48000 Hz, a loop of 0.28 s, 73 cycles: 260.7 Hz
    return looped(480, [(73, 7000), (74, 5000), (146, 4000), (147, 2500), (219, 2000), (292, 1000)])


def bass():     # 32000 Hz, a loop of 1.12 s, 73 cycles: 65.2 Hz
    return looped(1280, [(73, 11000), (146, 6000), (219, 3500), (292, 1800), (365, 900)])


def pluck():    # 22050 Hz, 2 s, 521.4 Hz; the high partials die away first
    length = 1575 * BLOCK
    out = []
    for n in range(length):
        left = (length - n) * 1024 // length
        slow, fast = left * left >> 10, left * left * left * left >> 30
        v = partials(n, length, [(1043, 13000 * slow >> 10), (2086, 6000 * fast >> 10), (3129, 4000 * fast >> 10)])
        out.append(v * n // 64 if n < 64 else v)
    return out


def chunk(name, body):
    return name + struct.pack('<I', len(body)) + body


def write(path, rate, pcm, loop):
    body = b'WAVE' + chunk(b'fmt ', struct.pack('<HHIIHH', 1, 1, rate, rate * 2, 2, 16))
    body += chunk(b'data', struct.pack(f'<{len(pcm)}h', *pcm))
    if loop:
        # One forward loop, for ever; the end is its last sample.
        body += chunk(b'smpl', struct.pack('<9I', 0, 0, 1000000000 // rate, 60, 0, 0, 0, 1, 0)
                      + struct.pack('<6I', 0, 0, 4 * BLOCK, len(pcm) - 1, 0, 0))
    path.write_bytes(chunk(b'RIFF', body))


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    where = Path(sys.argv[1])
    write(where / 'pad.wav', 48000, pad(), True)
    write(where / 'pluck.wav', 22050, pluck(), False)
    write(where / 'bass.wav', 32000, bass(), True)
