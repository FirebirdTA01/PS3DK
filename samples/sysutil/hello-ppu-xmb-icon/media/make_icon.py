#!/usr/bin/env python3
"""Draw the animated icon and encode it to icon.h264.

    python3 make_icon.py [--ffmpeg PROGRAM]

Needs Python 3 and an ffmpeg with x264.  A build of the sample does not run this
script: it uses the finished icon.h264 beside it.

Every wave has a whole number of periods in the length of the video, so the last
picture leads into the first one.
"""

import argparse
import math
import pathlib
import struct
import subprocess
import zlib

WIDTH, HEIGHT = 320, 176
FRAMES = 150  # 5 seconds at 30000/1001 pictures per second
KEYFRAME_EVERY = 15  # half a second
BARS = 20
BACKGROUND = (10, 14, 28)
LEFT, RIGHT = (40, 190, 255), (190, 80, 255)
HERE = pathlib.Path(__file__).resolve().parent


def color(bar):
    t = bar / (BARS - 1)
    return tuple(a + (b - a) * t for a, b in zip(LEFT, RIGHT))


def height(frame, bar):
    """The height of a bar in pixels.  With a multiple of 4 both ends are on even
    rows, where the half size color planes have a row of their own."""
    turn = 2 * math.pi * frame / FRAMES
    wave = 0.55 * math.sin(2 * turn - bar * 0.45) + 0.45 * math.sin(3 * turn + bar * 0.8)
    return 4 * round((64 + 34 * wave) / 4)


def yuv(rgb):
    """BT.709, limited range."""
    r, g, b = (c / 255 for c in rgb)
    y = 0.2126 * r + 0.7152 * g + 0.0722 * b
    return (round(16 + 219 * y), round(128 + 224 * (b - y) / 1.8556), round(128 + 224 * (r - y) / 1.5748))


def rows(frame, colors, background, step):
    """The rows of one plane; `step` is 2 for a plane of half the size."""
    pitch = WIDTH // BARS
    width = pitch // 2
    out = []
    for y in range(0, HEIGHT, step):
        row = bytearray(background * (WIDTH // step))
        unit = len(background)
        for bar in range(BARS):
            if abs(y + step / 2 - HEIGHT / 2) < height(frame, bar) / 2:
                x = (bar * pitch + 4) // step
                row[x * unit:(x + width // step) * unit] = colors[bar] * (width // step)
        out.append(bytes(row))
    return b"".join(out)


def picture(frame):
    """One picture as planar YUV 4:2:0."""
    bars, back = [yuv(color(b)) for b in range(BARS)], yuv(BACKGROUND)
    return b"".join(rows(frame, [bytes([c[p]]) for c in bars], bytes([back[p]]), 1 if p == 0 else 2) for p in range(3))


def write_png(path):
    """The first picture as the still icon."""
    data = rows(0, [bytes(round(v) for v in color(b)) for b in range(BARS)], bytes(BACKGROUND), 1)
    stride = WIDTH * 3
    raw = b"".join(b"\0" + data[i:i + stride] for i in range(0, len(data), stride))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))

    head = struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", head) + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--ffmpeg", default="ffmpeg", help="the ffmpeg program")
    ffmpeg = parser.parse_args().ffmpeg
    # aud and repeat-headers are what pamftool needs.  One thread gives the same
    # file every time with the same x264.
    x264 = f"aud=1:repeat-headers=1:keyint={KEYFRAME_EVERY}:min-keyint={KEYFRAME_EVERY}:scenecut=0:open-gop=0:bframes=0:cabac=0:slices=4:force-cfr=1"
    command = [
        ffmpeg, "-hide_banner", "-loglevel", "error", "-y",
        "-f", "rawvideo", "-pix_fmt", "yuv420p", "-s", f"{WIDTH}x{HEIGHT}", "-r", "30000/1001", "-i", "-",
        "-c:v", "libx264", "-threads", "1", "-profile:v", "main", "-level", "2.1", "-crf", "18",
        "-maxrate", "1200k", "-bufsize", "1200k", "-bf", "0",
        "-vf", "setsar=1", "-color_range", "tv", "-colorspace", "bt709", "-color_primaries", "bt709", "-color_trc", "bt709",
        "-x264-params", x264, "-f", "h264", str(HERE / "icon.h264"),
    ]
    subprocess.run(command, input=b"".join(picture(n) for n in range(FRAMES)), check=True)
    write_png(HERE / "ICON0.PNG")


if __name__ == "__main__":
    main()
