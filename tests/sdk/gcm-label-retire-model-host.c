/*
 * Host checks for samples/gcm/hello-ppu-gcm-label-retire/source/retire_model.h:
 * the pixel classes, colours, comparison and poison patterns the sample's
 * verdict rests on, and the command-segment walker.  Each check prints
 * PASS/FAIL; the exit status is the failure count (capped at 1).
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "retire_model.h"

static int failures;

static void check(int ok, const char *what)
{
    printf("  %s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok)
        ++failures;
}

/* A correct frame-f image, as the RSX would write it (alpha set). */
static void render(uint32_t *img, const uint8_t *cls, unsigned f)
{
    for (unsigned i = 0; i < RT_PIXELS; ++i) {
        uint32_t want = retire_expected(cls, f, i);
        img[i] = 0xff000000u | (want == 0xffffffffu ? 0x123456u : want);
    }
}

int main(void)
{
    static uint8_t cls[RT_PIXELS];
    static uint32_t img[RT_PIXELS];
    retire_build_classes(cls);

    /* Class table. */
    unsigned counts[RT_INSTANCES] = {0}, bg = 0, dc = 0;
    for (unsigned i = 0; i < RT_PIXELS; ++i) {
        if (cls[i] < RT_INSTANCES) ++counts[cls[i]];
        else if (cls[i] == RT_CLASS_BACKGROUND) ++bg;
        else if (cls[i] == RT_CLASS_DONTCARE) ++dc;
    }
    int interior_ok = 1;
    const unsigned side = 2u * RT_HALF - 2u;   /* 1-pixel band off each edge */
    for (unsigned i = 0; i < RT_INSTANCES; ++i)
        interior_ok &= counts[i] == side * side;
    check(interior_ok, "every instance has (2*half-2)^2 interior pixels");
    const unsigned outer = 2u * RT_HALF + 2u;
    check(dc == RT_INSTANCES * (outer * outer - side * side), "don't-care band is exactly 2 px wide per edge");
    check(bg + dc + RT_INSTANCES * side * side == RT_PIXELS, "classes cover every pixel once");
    int centres = 1;
    for (unsigned i = 0; i < RT_INSTANCES; ++i)
        centres &= cls[retire_cy(i) * RT_W + retire_cx(i)] == i;
    check(centres, "each instance centre has its own class");
    check(cls[0] == RT_CLASS_BACKGROUND, "corner pixel is background");

    /* Colours. */
    int distinct = 1, stale_differs = 1, not_poison = 1;
    for (unsigned f = 2; f < 10; ++f)
        for (unsigned i = 0; i < RT_INSTANCES; ++i) {
            for (unsigned j = i + 1; j < RT_INSTANCES; ++j)
                distinct &= retire_color(f, i) != retire_color(f, j);
            stale_differs &= retire_color(f, i) != retire_color(f - 2u, i);
            not_poison &= !retire_is_poison_rgb(retire_color(f, i)) && !retire_is_decoy_rgb(retire_color(f, i));
        }
    check(distinct, "instance colours are distinct within a frame");
    check(stale_differs, "a slot read one use late (f-2) has a different colour");
    check(not_poison && !retire_is_poison_rgb(RT_BACKGROUND) && !retire_is_decoy_rgb(RT_BACKGROUND),
          "poison and decoy colours never match a correct pixel");
    check(retire_instances(0) == 5 && retire_instances(3) == 8 && retire_instances(4) == 5,
          "frames draw 5..8 instances");

    /* Unused instance slots must read as background. */
    unsigned f5 = 0;  /* draws 5 instances: 5..7 are background */
    check(retire_expected(cls, f5, retire_cy(6) * RT_W + retire_cx(6)) == RT_BACKGROUND,
          "an instance not drawn this frame expects background");

    /* Comparison. */
    for (unsigned f = 0; f < 4; ++f) {
        render(img, cls, f);
        retire_diff d = retire_compare(img, RT_W, cls, f);
        char msg[96];
        snprintf(msg, sizeof msg, "frame %u: exact image has 0 mismatches over %u pixels", f, bg + RT_INSTANCES * side * side);
        check(d.mismatches == 0 && d.checked == bg + RT_INSTANCES * side * side, msg);
    }
    render(img, cls, 3);
    img[retire_cy(1) * RT_W + retire_cx(1)] ^= 0x000100u;
    retire_diff d1 = retire_compare(img, RT_W, cls, 3);
    check(d1.mismatches == 1 && d1.poison_like == 0, "one changed pixel is one mismatch, not poison");
    render(img, cls, 3);
    img[retire_cy(2) * RT_W + retire_cx(2)] = 0xff000000u | RT_POISON_RGB;
    retire_diff d2 = retire_compare(img, RT_W, cls, 3);
    check(d2.mismatches == 1 && d2.poison_like == 1, "a poison-coloured pixel counts as poison");
    render(img, cls, 3);
    img[0] = 0xff000000u | 0x123456u;   /* background corner wrong */
    check(retire_compare(img, RT_W, cls, 3).mismatches == 1, "a wrong background pixel is caught");
    render(img, cls, 1);   /* stale: frame f-2 image judged as frame 3 */
    retire_diff d3 = retire_compare(img, RT_W, cls, 3);
    check(d3.mismatches > 0, "a frame two uses old is rejected");
    /* Don't-care pixels are skipped. */
    render(img, cls, 3);
    unsigned dci = 0;
    while (cls[dci] != RT_CLASS_DONTCARE) ++dci;
    img[dci] = 0;
    check(retire_compare(img, RT_W, cls, 3).mismatches == 0, "a changed don't-care pixel is ignored");

    /* Segment walker. */
    const uint32_t ok_seg[] = { 0x00041ffcu, 0x1bad0000u, 0x00081ffcu, 1u, 2u, RT_RETURN_WORD };
    check(retire_walk_segment(ok_seg, 6) == 0, "walker: methods then RETURN is accepted");
    const uint32_t nop_seg[] = { 0u, RT_RETURN_WORD };
    check(retire_walk_segment(nop_seg, 2) == 0, "walker: NOP then RETURN is accepted");
    const uint32_t early[] = { RT_RETURN_WORD, 0u };
    check(retire_walk_segment(early, 2) == -1, "walker: RETURN not last is rejected (-1)");
    const uint32_t jump[] = { 0x00001001u, RT_RETURN_WORD };
    check(retire_walk_segment(jump, 2) == -2, "walker: JUMP (offset | 1) is rejected (-2)");
    const uint32_t oldjump[] = { 0x20001000u, RT_RETURN_WORD };
    check(retire_walk_segment(oldjump, 2) == -3, "walker: old-style JUMP is rejected (-3)");
    const uint32_t call[] = { 0x00001002u, RT_RETURN_WORD };
    check(retire_walk_segment(call, 2) == -4, "walker: CALL is rejected (-4)");
    const uint32_t noret[] = { 0x00041ffcu, 0u };
    check(retire_walk_segment(noret, 2) == -6, "walker: a segment with no RETURN is rejected (-6)");
    const uint32_t overrun[] = { 0x000c1ffcu, 0u, RT_RETURN_WORD };   /* count 3 swallows RETURN */
    check(retire_walk_segment(overrun, 3) == -8, "walker: a count past the segment end is rejected (-8)");
    const uint32_t ni_seg[] = { 0x40041ffcu, 7u, RT_RETURN_WORD };
    check(retire_walk_segment(ni_seg, 3) == 0, "walker: a non-incrementing method then RETURN is accepted");
    const uint32_t class100[] = { 0x80040000u, 0u, RT_RETURN_WORD };
    check(retire_walk_segment(class100, 3) == -7, "walker: class bits 100 are rejected (-7)");
    const uint32_t class011[] = { 0x60040000u, 0u, RT_RETURN_WORD };
    check(retire_walk_segment(class011, 3) == -7, "walker: class bits 011 are rejected (-7)");
    const uint32_t bit16[] = { 0x00050000u, 0u, RT_RETURN_WORD };
    check(retire_walk_segment(bit16, 3) == -7, "walker: a method with bit 16 set is rejected (-7)");
    const uint32_t low11[] = { 0x00041ffbu, 0u, RT_RETURN_WORD };
    check(retire_walk_segment(low11, 3) == -7, "walker: low bits 11 are rejected (-7)");

    /* The segment poison the sample writes (retire_segment_poison_word):
     * every word, read as a header from any offset, is a NOP, so a poisoned
     * area followed by RETURN is a valid segment wherever the GPU lands. */
    enum { PW = 4096 };
    static uint32_t poison[PW + 1];
    int all_nop = 1;
    for (unsigned k = 0; k < PW; ++k) {
        poison[k] = retire_segment_poison_word(k);
        all_nop &= poison[k] == 0u;
    }
    poison[PW] = RT_RETURN_WORD;
    check(all_nop, "segment poison: every word is a NOP header");
    int every_offset = 1;
    for (unsigned k = 0; k < PW; ++k)
        every_offset &= retire_walk_segment(poison + k, PW + 1 - k) == 0;
    check(every_offset, "segment poison: walking from any offset reaches the RETURN");

    printf("label-retire model: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
