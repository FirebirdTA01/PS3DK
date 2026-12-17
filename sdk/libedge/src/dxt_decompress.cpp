// DXT1, DXT3 and DXT5 decoder for blocks in local store.  Interpolated values
// are rounded to the nearest; the RSX may differ in the last bit.
#include <edge/dxt/edgedxt.h>

#include "vec.h"

namespace {

inline uint32_t word(const uint32_t *p)
{
#ifdef __SPU__
    return *p;
#else
    return __builtin_bswap32(*p);
#endif
}

// 5:6:5 to 0x00RRGGBB.
inline uint32_t expand(uint32_t c)
{
    const uint32_t r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    return (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}

// (a * wa + b * wb) / 3 or / 2 in each byte, nearest.
inline uint32_t mix(uint32_t a, uint32_t b, uint32_t wa, uint32_t wb)
{
    const uint32_t sum = wa + wb;
    uint32_t out = 0;
    for (int shift = 16; shift >= 0; shift -= 8) {
        const uint32_t x = ((a >> shift) & 255) * wa + ((b >> shift) & 255) * wb + (sum >> 1);
        out |= (sum == 3 ? (x * 43691u) >> 17 : x >> 1) << shift;
    }
    return out;
}

// The four rows of a colour block.  HOLES: the order of the two colours may
// select the mode with three points and transparent pixels.
inline void colours(vu row[4], const uint32_t *in, bool holes)
{
    const uint32_t ends = little(word(in));          // c1 c0
    const uint32_t c0 = ends & 0xffff, c1 = ends >> 16, a = expand(c0), b = expand(c1);
    const uint32_t index = word(in + 1);                        // row 0 first
    const bool four = !holes || c0 > c1;
    const vu points = four
        ? (vu){ a, b, mix(a, b, 2, 1), mix(a, b, 1, 2) } | splat_u(0xff000000u)
        : (vu){ a | 0xff000000u, b | 0xff000000u, mix(a, b, 1, 1) | 0xff000000u, 0 };

    for (int i = 0; i < 4; ++i) {
        const uint32_t bits = index >> (24 - 8 * i);
        const vu k = (splat_u(bits) >> (vu){ 0, 2, 4, 6 }) & splat_u(3);
        // Word K of the points.
        const vu order = k * splat_u(0x04040404u) + splat_u(0x00010203u);
        row[i] = (vu)bytes((vb)points, (vb)order);
    }
}

template <class Decode>
inline void each(const void *in, uint32_t size, void *out, uint32_t stride, uint32_t count, Decode decode)
{
    const uint8_t *from = reinterpret_cast<const uint8_t *>(uintptr_t(in) & ~uintptr_t(size - 1));
    uint8_t *to = reinterpret_cast<uint8_t *>(uintptr_t(out) & ~uintptr_t(15));

    stride &= ~15u;
    for (; count; --count, from += size, to += 16) {
        vu row[4];
        decode(row, reinterpret_cast<const uint32_t *>(from));
        for (int i = 0; i < 4; ++i)
            store_words(to + i * stride, row[i]);
    }
}

inline vu with_alpha(vu colour, vu alpha)
{
    return (colour & splat_u(0x00ffffffu)) | alpha << 24;
}

}   // namespace

void edgeDxtDecompress1(const void *inputBlocks, void *outputPixels, uint32_t rowStride, uint32_t blockCount)
{
    each(inputBlocks, 8, outputPixels, rowStride, blockCount,
         [](vu row[4], const uint32_t *in) { colours(row, in, true); });
}

void edgeDxtDecompress3(const void *inputBlocks, void *outputPixels, uint32_t rowStride, uint32_t blockCount)
{
    each(inputBlocks, 16, outputPixels, rowStride, blockCount, [](vu row[4], const uint32_t *in) {
        colours(row, in + 2, false);
        const uint32_t half[2] = { little(word(in)), little(word(in + 1)) };
        for (int i = 0; i < 4; ++i) {
            const vu k = (splat_u(half[i >> 1] >> (16 * (i & 1))) >> (vu){ 0, 4, 8, 12 }) & splat_u(15);
            row[i] = with_alpha(row[i], k * splat_u(17));
        }
    });
}

void edgeDxtDecompress5(const void *inputBlocks, void *outputPixels, uint32_t rowStride, uint32_t blockCount)
{
    each(inputBlocks, 16, outputPixels, rowStride, blockCount, [](vu row[4], const uint32_t *in) {
        colours(row, in + 2, false);
        const uint32_t first = little(word(in)), second = little(word(in + 1));
        const uint32_t a0 = first & 255, a1 = (first >> 8) & 255;
        // Two rows of twelve bits are in each half.
        const uint32_t half[2] = { (first >> 16 | second << 16) & 0xffffff, second >> 8 };
        // All eight values at once, then a byte shuffle picks one for each pixel.
        vu low, high;
        if (a0 > a1) {
            low = (splat_u(a0) * (vu){ 7, 0, 6, 5 } + splat_u(a1) * (vu){ 0, 7, 1, 2 } + splat_u(3)) * splat_u(9363);
            high = (splat_u(a0) * (vu){ 4, 3, 2, 1 } + splat_u(a1) * (vu){ 3, 4, 5, 6 } + splat_u(3)) * splat_u(9363);
        } else {
            low = (splat_u(a0) * (vu){ 5, 0, 4, 3 } + splat_u(a1) * (vu){ 0, 5, 1, 2 } + splat_u(2)) * splat_u(13108);
            high = (splat_u(a0) * (vu){ 2, 1, 0, 0 } + splat_u(a1) * (vu){ 3, 4, 0, 0 } + splat_u(2)) * splat_u(13108);
            high = (high & (vu){ ~0u, ~0u, 0, 0 }) | (vu){ 0, 0, 0, 255u << 16 };
        }
        // Value K (0 to 3) is byte 4 K + 1, value 4 + K is byte 4 K + 2.
        const vb ramp = (vb)((low & splat_u(0x00ff0000)) | (high & splat_u(0x00ff0000)) >> 8);

        for (int i = 0; i < 4; ++i) {
            const vu k = (splat_u(half[i >> 1] >> (12 * (i & 1))) >> (vu){ 0, 3, 6, 9 }) & splat_u(7);
            const vu order = ((k & splat_u(3)) << 26) + (k >> 2 << 24) + splat_u(0x01000000);
            row[i] = (row[i] & splat_u(0x00ffffffu)) | ((vu)bytes(ramp, (vb)order) & splat_u(0xff000000u));
        }
    });
}
