#ifndef VTF_READBACK_JUDGE_H
#define VTF_READBACK_JUDGE_H
#include <stdint.h>

enum { VTF_W = 128, VTF_H = 128, VTF_COUNT = 16 };
#define VTF_CLEAR UINT32_C(0xff102030)
#define VTF_MARK UINT32_C(0xffffffff)

static int vtf_displacement(int vertex, int draw)
{
    return draw ? 16 - vertex : vertex + 1;
}

/* Pixel centers never lie on an edge: each marker is an integer-edge 4x4
 * rectangle, translated by a whole number of pixels. Each grid vertex has
 * its own marker, including all boundary vertices, so interpolation cannot
 * hide a wrong vertex. Positive NDC Y moves upwards in this viewport. */
static uint32_t vtf_expected_pixel(int x, int y, int draw, int zero)
{
    int i;
    for (i = 0; i < VTF_COUNT; ++i) {
        int left = 20 + (i % 4) * 28 - 2;
        int top = 20 + (i / 4) * 28 - 2;
        if (!zero) top -= vtf_displacement(i, draw);
        if (x >= left && x < left + 4 && y >= top && y < top + 4)
            return VTF_MARK;
    }
    return VTF_CLEAR;
}

static unsigned vtf_judge(const uint32_t *pixels, int draw)
{
    /* The counter is volatile so the judge keeps a plain word compare and
     * conditional increment.  This judge first exposed a PPU compiler bug
     * that miscounted "count += (word != constant)" for constants with the
     * top bit set; that was fixed in v0.16.4 and is guarded by
     * tests/regression/ppu-compare-carry.  Volatile is kept as a cheap
     * belt-and-braces measure. */
    volatile unsigned bad = 0;
    int x, y;
    for (y = 0; y < VTF_H; ++y)
        for (x = 0; x < VTF_W; ++x)
            if (pixels[y * VTF_W + x] != vtf_expected_pixel(x, y, draw, 0))
                ++bad;
    return bad;
}
#endif
