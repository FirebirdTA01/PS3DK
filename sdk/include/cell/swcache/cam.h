/* cell/swcache/cam.h - find one of 16 words (SPU). */
#ifndef __PS3DK_CELL_SWCACHE_CAM_H__
#define __PS3DK_CELL_SWCACHE_CAM_H__

#include <stdint.h>

#include <cell/swcache/define.h>

#if defined(__SPU__) && defined(__cplusplus)
#include <spu_intrinsics.h>

namespace cell {
namespace swcache {

typedef __vector unsigned int __CamVector __attribute__((may_alias));

/* Index of the first word equal to key, or -1.  words is 16-byte aligned. */
static __CELL_SWCACHE_ALWAYS_INLINE int __camFind16(const uint32_t *words,
                                                    uint32_t key)
{
    const __CamVector *v = reinterpret_cast<const __CamVector *>(words);
    const vec_uint4 k = spu_splats(key);
    const unsigned int bits =
        (spu_extract(spu_gather(spu_cmpeq((vec_uint4)v[0], k)), 0) << 12) |
        (spu_extract(spu_gather(spu_cmpeq((vec_uint4)v[1], k)), 0) << 8) |
        (spu_extract(spu_gather(spu_cmpeq((vec_uint4)v[2], k)), 0) << 4) |
        spu_extract(spu_gather(spu_cmpeq((vec_uint4)v[3], k)), 0);
    return bits ? __builtin_clz(bits) - 16 : -1;
}

} /* namespace swcache */
} /* namespace cell */
#endif

#endif /* __PS3DK_CELL_SWCACHE_CAM_H__ */
