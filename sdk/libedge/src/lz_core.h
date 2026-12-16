/* The codecs of libedgelzma and libedgelzo.  Each call handles one segment
   that lies completely in memory, and stays inside both buffers whatever the
   data is.  Plain C: the host test compares them with other implementations.  */
#ifndef PS3DK_EDGE_LZ_CORE_H
#define PS3DK_EDGE_LZ_CORE_H

#include <stdint.h>

enum {
    PS3DK_LZ_DATA = -1,    /* not a valid stream */
    PS3DK_LZ_SIZE = -2     /* more output than DST_SIZE */
};

/* A raw LZMA stream; PROPERTIES is the byte (pb * 5 + lp) * 9 + lc, with
   lc + lp <= 4.  The stream may end with the end marker or without one, when
   DST_SIZE bytes are out.  0, or an error.  */
int ps3dk_lzma_decode(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                      uint32_t src_size, unsigned properties, uint32_t *written);

/* An LZO1X stream with its end marker.  0, or an error.  */
int ps3dk_lzo1x_decode(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                       uint32_t src_size, uint32_t *written);

/* Compress at most 64 KB.  Returns the size, or 0 if DST_SIZE is too small.  */
uint32_t ps3dk_lzo1x_encode(uint8_t *dst, uint32_t dst_size, const uint8_t *src,
                            uint32_t src_size);

#endif
