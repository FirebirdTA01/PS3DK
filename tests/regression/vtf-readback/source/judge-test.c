#include "judge.h"
#include <stdio.h>

int main(void)
{
    static uint32_t pixels[VTF_W * VTF_H];
    int x, y, draw;
    unsigned failed = 0;
    for (draw = 0; draw < 2; ++draw) {
        for (y = 0; y < VTF_H; ++y)
            for (x = 0; x < VTF_W; ++x)
                pixels[y * VTF_W + x] = vtf_expected_pixel(x, y, draw, 0);
        failed += vtf_judge(pixels, draw) != 0;
        failed += vtf_judge(pixels, 1 - draw) == 0; /* stale previous draw */
        pixels[0] ^= 1;
        failed += vtf_judge(pixels, draw) == 0; /* one stray pixel */
        for (y = 0; y < VTF_H; ++y)
            for (x = 0; x < VTF_W; ++x)
                pixels[y * VTF_W + x] = vtf_expected_pixel(x, y, draw, 1);
        failed += vtf_judge(pixels, draw) == 0; /* bypassed VTF */
        for (x = 0; x < VTF_W * VTF_H; ++x) pixels[x] = VTF_CLEAR;
        failed += vtf_judge(pixels, draw) == 0; /* no draw */
    }
    printf("VTF judge controls: 10 checks, %u failed\n", failed);
    return failed ? 1 : 0;
}
