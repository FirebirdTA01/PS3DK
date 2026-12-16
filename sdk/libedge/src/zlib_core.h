/* The two codecs of libedgezlib: raw deflate data (RFC 1951), no header.  */
#ifndef PS3DK_EDGE_ZLIB_CORE_H
#define PS3DK_EDGE_ZLIB_CORE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    PS3DK_INFLATE_DATA = -1,   /* the compressed data is damaged or cut off */
    PS3DK_INFLATE_SIZE = -2    /* it gives more than dst_size bytes */
};

/* Returns 0 and the number of bytes in *written, or one of the above.  */
int ps3dk_inflate_raw(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                      uint32_t src_size, uint32_t *written);

/* Level 0 stores, 1 is the fastest and 9 the smallest.  Returns 0 and the
   size in *written, or -1 if the result does not fit in dst_size bytes.
   src_size is at most 64 KB.  */
int ps3dk_deflate_raw(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                      uint32_t src_size, uint32_t level, uint32_t *written);

#ifdef __cplusplus
}
#endif
#endif
