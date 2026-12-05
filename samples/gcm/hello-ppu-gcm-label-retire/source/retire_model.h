/*
 * Pure model of the label-retire test: the image a correct frame produces,
 * the poison patterns, and a command-segment walker.  No GCM calls, so the
 * host can compile and check it (see README.md).
 */
#ifndef RETIRE_MODEL_H
#define RETIRE_MODEL_H

#include <stdint.h>

#define RT_W 512u
#define RT_H 256u
#define RT_PIXELS (RT_W * RT_H)

#define RT_INSTANCES 8u          /* instance rows per slot (4 x 2 grid)   */
#define RT_CHUNK 4u              /* instances per indexed draw             */
#define RT_VERTS 4u              /* mesh vertex count = divider value      */
#define RT_CELL 128u             /* grid cell, pixels                      */
#define RT_HALF 48u              /* quad half extent, pixels               */
#define RT_BACKGROUND 0x202830u  /* clear colour, 24 bits                  */
#define RT_POISON_RGB 0x8040bfu  /* colour every poison pattern draws      */
#define RT_DECOY_RGB  0x40bf80u  /* decoy rows' colour (ctl-seg payload poison) */

/* Class table entry values for retire_class(). */
#define RT_CLASS_BACKGROUND 0xfeu
#define RT_CLASS_DONTCARE   0xffu

/* Frame f draws 5..8 instances, so the segment words differ per frame. */
static inline unsigned retire_instances(unsigned f) { return 5u + (f & 3u); }

/* Colour (24-bit RGB) of instance i in frame f: the eight corners of the
 * RGB cube, rotating each frame, channels 0 or 255 only so a correct
 * render is exact.  A slot read one use late (f - 2) shows other colours. */
static inline uint32_t retire_color(unsigned f, unsigned i)
{
    unsigned k = (i + f) & 7u;
    return ((k & 1u) ? 0xff0000u : 0u) | ((k & 2u) ? 0x00ff00u : 0u) |
           ((k & 4u) ? 0x0000ffu : 0u);
}

/* Centre of instance i in pixels. */
static inline unsigned retire_cx(unsigned i) { return RT_CELL / 2u + RT_CELL * (i & 3u); }
static inline unsigned retire_cy(unsigned i) { return RT_CELL / 2u + RT_CELL * (i >> 2); }

/* Per-pixel class: instance index 0..7, background, or don't-care (one pixel
 * band around every quad edge, where rasterisation rules are not tested). */
static inline void retire_build_classes(uint8_t *cls)
{
    for (unsigned y = 0; y < RT_H; ++y)
        for (unsigned x = 0; x < RT_W; ++x) {
            uint8_t c = RT_CLASS_BACKGROUND;
            for (unsigned i = 0; i < RT_INSTANCES; ++i) {
                int x0 = (int)(retire_cx(i) - RT_HALF), x1 = (int)(retire_cx(i) + RT_HALF);
                int y0 = (int)(retire_cy(i) - RT_HALF), y1 = (int)(retire_cy(i) + RT_HALF);
                int xi = (int)x, yi = (int)y;
                if (xi >= x0 + 1 && xi < x1 - 1 && yi >= y0 + 1 && yi < y1 - 1) { c = (uint8_t)i; break; }
                if (xi >= x0 - 1 && xi < x1 + 1 && yi >= y0 - 1 && yi < y1 + 1) c = RT_CLASS_DONTCARE;
            }
            cls[y * RT_W + x] = c;
        }
}

/* Expected 24-bit colour for class c in frame f; 0xffffffff means skip. */
static inline uint32_t retire_expected(const uint8_t *cls, unsigned f, unsigned idx)
{
    uint8_t c = cls[idx];
    if (c == RT_CLASS_DONTCARE) return 0xffffffffu;
    if (c == RT_CLASS_BACKGROUND || c >= retire_instances(f)) return RT_BACKGROUND;
    return retire_color(f, c);
}

typedef struct {
    unsigned mismatches;   /* pixels that differ from the expected image */
    unsigned poison_like;  /* mismatching pixels that are poison colour  */
    unsigned checked;      /* pixels compared (class table not don't-care) */
} retire_diff;

static inline int retire_is_poison_rgb(uint32_t rgb)
{
    int dr = (int)((rgb >> 16) & 0xffu) - (int)((RT_POISON_RGB >> 16) & 0xffu);
    int dg = (int)((rgb >> 8) & 0xffu) - (int)((RT_POISON_RGB >> 8) & 0xffu);
    int db = (int)(rgb & 0xffu) - (int)(RT_POISON_RGB & 0xffu);
    return dr >= -2 && dr <= 2 && dg >= -2 && dg <= 2 && db >= -2 && db <= 2;
}

/* Accounting only: the decoy colour counts as poison-coloured for ctl-seg. */
static inline int retire_is_decoy_rgb(uint32_t rgb)
{
    int dr = (int)((rgb >> 16) & 0xffu) - (int)((RT_DECOY_RGB >> 16) & 0xffu);
    int dg = (int)((rgb >> 8) & 0xffu) - (int)((RT_DECOY_RGB >> 8) & 0xffu);
    int db = (int)(rgb & 0xffu) - (int)(RT_DECOY_RGB & 0xffu);
    return dr >= -2 && dr <= 2 && dg >= -2 && dg <= 2 && db >= -2 && db <= 2;
}

/* Compare a readback image (row pitch in 32-bit words) with frame f. */
static inline retire_diff retire_compare(const volatile uint32_t *pix, unsigned pitch_words,
                                         const uint8_t *cls, unsigned f)
{
    retire_diff d = {0, 0, 0};
    for (unsigned y = 0; y < RT_H; ++y)
        for (unsigned x = 0; x < RT_W; ++x) {
            uint32_t want = retire_expected(cls, f, y * RT_W + x);
            if (want == 0xffffffffu) continue;
            uint32_t got = pix[y * pitch_words + x] & 0xffffffu;
            ++d.checked;
            if (got != want) {
                ++d.mismatches;
#ifdef RETIRE_SEG_PAYLOAD
                if (retire_is_poison_rgb(got) || retire_is_decoy_rgb(got)) ++d.poison_like;
#else
                if (retire_is_poison_rgb(got)) ++d.poison_like;
#endif
            }
        }
    return d;
}

/* ---- Poison patterns ------------------------------------------------- */

/* Vertex rows: coordinates far outside any viewport. */
#define RT_POISON_VERTEX_F 1.0e9f
/* Replicated index words (local memory): valid 32-bit indices far from the
 * mesh's own vertices; with divide-by-4 they select instance rows about 16 KiB
 * on, still inside the IO-mapped region (never an unmapped read). */
static inline uint32_t retire_poison_index(unsigned k) { return 0x3f0u + k; }
/* Segment words (positive arms only, after the label): every word zero.
 * Read as a header a zero is a NOP (count 0); read as data it is harmless.
 * main.c's poison_segment writes exactly these words, and the host test
 * checks them, so a change to the poison cannot leave the test checking
 * something the sample no longer writes. */
static inline uint32_t retire_segment_poison_word(unsigned k) { (void)k; return 0u; }

/* Instance rows poison (64-byte rows: place, colour, mul, add): scale 4
 * around the origin (covers the surface) in the poison colour. */

/* ---- Segment walker --------------------------------------------------- */

#define RT_RETURN_WORD 0x00020000u

/* Walk a segment as an RSX command stream.  A word is classified by its
 * whole class bits, as the GCM debug checker does:
 *   bits 1:0  01 jump (offset | 1), 10 call (offset | 2), 11 reserved;
 *   bits 1:0  00: the RETURN word 0x00020000, or by bits 31:29: 001 old-style
 *             jump, 000 incrementing method, 010 non-incrementing method,
 *             anything else reserved; a method also needs bits 17:16 clear.
 * Accept only NOPs, methods whose data stays inside the segment, and exactly
 * one RETURN, which must be the last word, so a segment can never leave
 * itself.  Returns 0 for a well-formed segment, otherwise a negative code. */
static inline int retire_walk_segment(const uint32_t *w, unsigned n)
{
    unsigned i = 0;
    while (i < n) {
        uint32_t h = w[i];
        if (h == RT_RETURN_WORD) return (i + 1u == n) ? 0 : -1;
        if ((h & 3u) == 1u) return -2;              /* JUMP (offset | 1)  */
        if ((h & 3u) == 2u) return -4;              /* CALL           */
        if ((h & 3u) == 3u) return -7;              /* reserved low bits  */
        if ((h >> 29) == 1u) return -3;             /* old-style JUMP     */
        if ((h >> 29) != 0u && (h >> 29) != 2u) return -7; /* reserved class */
        if (h & 0x00030000u) return -7;             /* reserved bits 17:16 */
        if (h == 0u) { ++i; continue; }             /* NOP            */
        unsigned count = (h >> 18) & 0x7ffu;
        if (count == 0u) return -5;                 /* headerless     */
        if (count > n - i - 1u) return -8;          /* data past the end  */
        i += 1u + count;
    }
    return -6;                                      /* no RETURN      */
}

#endif /* RETIRE_MODEL_H */
