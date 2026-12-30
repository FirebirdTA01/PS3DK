#!/usr/bin/env python3
"""Writes tune.wav, the sound of this sample: a short pick-up, then a melody that loops.

    make-tune.py OUT.wav               the sound, with its loop in a smpl chunk
    make-tune.py --passes N OUT.wav    the loop written out N times, without a smpl chunk

48000 Hz, 16 bit, mono.  Only whole numbers are used, so every computer writes
the same bytes.  No note rings longer than two steps, and the last two steps of
the pick-up are the last two steps of the loop.  What sounds before the loop
starts is therefore the same as what sounds before it ends, and the jump back
is not heard.
"""
import struct
import sys

RATE = 48000
STEP = 12012                    # samples of an eighth note, a multiple of 28 (one VAG block)
ATTACK = 240                    # 5 ms
LEAD, BASS = 9000, 6500         # loudness of the two voices

# One entry per step: the note in thousandths of a hertz, or 0.
C3, F3, G3 = 130813, 174614, 195998
C5, D5, E5, F5, G5, A5, C6 = 523251, 587330, 659255, 698456, 783991, 880000, 1046502
LOOP_LEAD = [C5, E5, G5, C6, A5, F5, A5, C6, G5, E5, D5, G5]
LOOP_BASS = [C3, 0, G3, 0, F3, 0, C3, 0, G3, 0, G3, 0]
INTRO_LEAD = [G5, E5] + LOOP_LEAD[-2:]
INTRO_BASS = [C3, 0] + LOOP_BASS[-2:]


def sine(phase):
    """A sine as two parabolas: phase 0..65535 is one turn, the result -32768..32768."""
    x = phase if phase < 32768 else phase - 65536
    return x * (32768 - abs(x)) >> 13


def add_note(out, start, millihertz, loudness, length):
    turn = millihertz * 65536       # per sample, in 1/(1000 * RATE) of a phase unit
    for n in range(min(length, len(out) - start)):
        phase = n * turn // (1000 * RATE) & 0xffff
        tone = 3 * sine(phase) + sine(2 * phase & 0xffff)       # with some of the octave
        left = length - n
        volume = loudness * left // length * left // length     # dies away to 0
        if n < ATTACK:
            volume = volume * n // ATTACK
        out[start + n] += tone * volume >> 17


def tune(passes):
    lead, bass = INTRO_LEAD + LOOP_LEAD * passes, INTRO_BASS + LOOP_BASS * passes
    out = [0] * (len(lead) * STEP)
    for step, (high, low) in enumerate(zip(lead, bass)):
        if high:
            add_note(out, step * STEP, high, LEAD, 2 * STEP)
        if low:
            add_note(out, step * STEP, low, BASS, 2 * STEP)
    return out


def chunk(name, body):
    return name + struct.pack('<I', len(body)) + body


def main(args):
    passes = None
    if len(args) == 3 and args[0] == '--passes':
        passes, args = int(args[1]), args[2:]
    if len(args) != 1:
        sys.exit(__doc__)
    pcm = tune(passes or 1)
    body = b'WAVE' + chunk(b'fmt ', struct.pack('<HHIIHH', 1, 1, RATE, RATE * 2, 2, 16))
    body += chunk(b'data', struct.pack(f'<{len(pcm)}h', *pcm))
    if passes is None:
        start, end = len(INTRO_LEAD) * STEP, len(pcm)
        # One forward loop, for ever; the end is its last sample.
        body += chunk(b'smpl', struct.pack('<9I', 0, 0, 1000000000 // RATE, 60, 0, 0, 0, 1, 0)
                      + struct.pack('<6I', 0, 0, start, end - 1, 0, 0))
    with open(args[0], 'wb') as f:
        f.write(chunk(b'RIFF', body))


if __name__ == '__main__':
    main(sys.argv[1:])
