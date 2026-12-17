// For the parts of libedgegeom that run on the SPU only.
#ifndef PS3DK_EDGE_GEOM_CONTEXT_H
#define PS3DK_EDGE_GEOM_CONTEXT_H

#include <edge/geom/edgegeom.h>
#include <spu_mfcio.h>

#include "geom_core.h"

namespace ps3dk_geom {

constexpr uint32_t round_up(uint32_t x, uint32_t to) { return (x + to - 1) & -to; }

inline uint8_t *round_up(uint8_t *p, uint32_t to) { return (uint8_t *)round_up((uint32_t)p, to); }

// Transfers of any multiple of 16 bytes.
inline void get(void *ls, uint32_t ea, uint32_t size, uint32_t tag)
{
    for (uint8_t *p = (uint8_t *)ls; size > 0;) {
        const uint32_t part = size < 16384 ? size : 16384;
        mfc_get(p, ea, part, tag, 0, 0);
        p += part;
        ea += part;
        size -= part;
    }
}

inline void put(void *ls, uint32_t ea, uint32_t size, uint32_t tag)
{
    for (uint8_t *p = (uint8_t *)ls; size > 0;) {
        const uint32_t part = size < 16384 ? size : 16384;
        mfc_put(p, ea, part, tag, 0, 0);
        p += part;
        ea += part;
        size -= part;
    }
}

inline void wait(uint32_t tag)
{
    mfc_write_tag_mask(1u << tag);
    mfc_read_tag_status_all();
}

// False: the RSX reads the indexes of the input.
inline bool indexes_from_spu(const EdgeGeomSpuContext *ctx) { return ctx->spuConfigInfo.indexesOffset == 0xffffffffu; }

struct Attribute {
    const EdgeGeomAttributeBlock *block;
    const EdgeGeomAttributeFixedBlock *fixed;   // FIXED_POINT only, as the next
    const int32_t *offsets;
};

// Calls DO for each attribute of FORMAT.
template <class Do>
inline void attributes(const EdgeGeomVertexStreamDescription *format, const void *fixed_offsets, Do action)
{
    const int32_t *offsets = (const int32_t *)fixed_offsets;
    for (uint32_t i = 0; i < format->numAttributes; ++i) {
        const EdgeGeomAttributeBlock *const block = &format->blocks[i].attributeBlock;
        Attribute a = { block, nullptr, offsets };
        if (block->format == EDGE_GEOM_ATTRIBUTE_FORMAT_FIXED_POINT) {
            a.fixed = (const EdgeGeomAttributeFixedBlock *)((const uint8_t *)format->blocks + block->fixedBlockOffset);
            if (offsets) offsets += 4;
        }
        action(a);
    }
}

} // namespace ps3dk_geom

#endif
