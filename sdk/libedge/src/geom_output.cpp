// libedgegeom: memory for the output, the transfers, and the commands that make
// the RSX draw it.
#include "geom_context.h"

#include <string.h>

using namespace ps3dk_geom;

namespace {

const EdgeGeomVertexStreamDescription *output_format(const EdgeGeomSpuContext *ctx, uint32_t id)
{
    const EdgeGeomVertexStreamDescription *const format = rsx_format(id);
    return format ? format : ctx->customFormatInfo.outputStreamDesc;
}

// Of the compressed vertexes.
uint32_t output_size(EdgeGeomSpuContext *ctx)
{
    return round_up(edgeGeomGetOutputVertexStride(ctx, ctx->spuConfigInfo.outputVertexFormatId) * ctx->spuConfigInfo.numVertexes, 128);
}

void place(EdgeGeomAllocationInfo *info, uint32_t size, EdgeGeomLocation *where)
{
    where->location = info->location;
    edgeGeomUseOutputSpace(info, size, &where->ea, &where->offset);
    info->isVertexData = true;
}

// Where SIZE bytes fit into a ring; 0 if they do not yet.  All that was
// allocated before the address CACHEDFREE is free again.  What is between it
// and CURRENTEA is in use; if they are equal, nothing is.
uint32_t ring_place(const EdgeGeomRingBufferInfo &ring, uint32_t size)
{
    const uint32_t done = ring.cachedFree, now = ring.currentEa;
    if (done == 0) return 0;
    if (now < done) return size < done - now ? now : 0;     // never as far as DONE
    if (size <= ring.endEa - now) return now;
    return size < done - ring.startEa ? ring.startEa : 0;
}

// Two images of the hole in the free memory, at the same place in a line of 128
// bytes as the hole itself: the new commands, and what is there now.
struct Hole {
    uint8_t *commands, *before;
    uint32_t size, lines;
};

Hole hole_of(EdgeGeomSpuContext *ctx, uint32_t ea)
{
    const uint32_t size = 16u * ctx->spuConfigInfo.commandBufferHoleSize, at = ea & 127, lines = round_up(at + size, 128);
    uint8_t *const base = round_up(ctx->freePtr, 128);
    EDGE_ASSERT(base + 2 * lines <= (uint8_t *)ctx->ioBufferEnd);
    return { base + at, base + lines + at, size, lines };
}

} // namespace

extern "C" {

uint32_t edgeGeomGetOutputVertexStride(EdgeGeomSpuContext *ctx, uint32_t id)
{
    if (!rsx_format(id) && ctx->customFormatInfo.outputStrideCallback) return ctx->customFormatInfo.outputStrideCallback(ctx, id);
    const EdgeGeomVertexStreamDescription *const format = output_format(ctx, id);
    return format ? format->stride : 0;
}

uint32_t edgeGeomCalculateDefaultOutputSize(EdgeGeomSpuContext *ctx, uint32_t num_indexes)
{
    return (indexes_from_spu(ctx) ? round_up(2 * num_indexes, 16) : 0) + output_size(ctx);
}

bool edgeGeomAllocateOutputSpace(EdgeGeomSpuContext *ctx, uint32_t buffer_ea, uint32_t size, EdgeGeomAllocationInfo *info, uint32_t spu)
{
    const uint32_t tag = ctx->inputDmaTag;
    memset(info, 0, sizeof *info);
    if (buffer_ea & EDGE_GEOM_DIRECT_OUTPUT_TO_LOCAL_MEMORY) {
        info->ea = buffer_ea & ~3u;
        info->location = buffer_ea & 1 ? CELL_GCM_LOCATION_MAIN : CELL_GCM_LOCATION_LOCAL;
        // The program knows the offset of main memory.
        info->offset = info->location == CELL_GCM_LOCATION_LOCAL ? info->ea & 0x0fffffff : 0;
        return true;
    }

    size = round_up(size, 128);
    EdgeGeomSharedBufferInfo shared;
    EdgeGeomRingBufferInfo ring;
    const uint32_t ring_ea = buffer_ea + sizeof shared + spu * sizeof ring;
    get(&shared, buffer_ea, sizeof shared, tag);
    get(&ring, ring_ea, sizeof ring, tag);
    wait(tag);
    const bool has_shared = shared.startEa != shared.endEa;

    while (ring.startEa != ring.endEa) {
        if (const uint32_t at = ring_place(ring, size)) {
            info->wrapped = at < ring.currentEa;
            ring.currentEa = at + size;
            put(&ring, ring_ea, sizeof ring, tag);
            info->ea = at;
            info->offset = ring.startOffset + (at - ring.startEa);
            info->location = ring.locationId;
            info->endEa = at + size;
            info->rsxLabelEa = ring.rsxLabelEa;
            wait(tag);
            return true;
        }
        vu label;
        get(&label, ring.rsxLabelEa & ~15u, sizeof label, tag);
        wait(tag);
        const uint32_t done = label[ring.rsxLabelEa >> 2 & 3];
        if (done == ring.cachedFree && has_shared) break;
        ring.cachedFree = done;
    }
    if (!has_shared) return false;

    uint32_t at;
    bool fits;
    do {
        mfc_getllar(&shared, buffer_ea, 0, 0);
        mfc_read_atomic_status();
        at = round_up(shared.currentEa, 128);
        fits = at + size <= shared.endEa;
        if (fits) shared.currentEa = at + size;
        else shared.failedAllocSize += size;
        mfc_putllc(&shared, buffer_ea, 0, 0);
    } while (mfc_read_atomic_status() & MFC_PUTLLC_STATUS);
    if (!fits) return false;
    info->ea = at;
    info->offset = shared.startOffset + (at - shared.startEa);
    info->location = shared.locationId;
    return true;
}

bool edgeGeomIsAllocatedFromRingBuffer(EdgeGeomAllocationInfo *info) { return info->rsxLabelEa != 0; }

void edgeGeomOutputIndexes(EdgeGeomSpuContext *ctx, uint32_t count, EdgeGeomAllocationInfo *info, EdgeGeomLocation *where)
{
    const uint32_t size = round_up(2 * count, 16);
    place(info, size, where);
    put(ctx->indexes, where->ea, size, ctx->outputDmaTag);
}

void *edgeGeomCompressVertexes(EdgeGeomSpuContext *ctx)
{
    const uint32_t id = ctx->spuConfigInfo.outputVertexFormatId, n = ctx->spuConfigInfo.numVertexes;
    uint8_t *const out = round_up(ctx->freePtr, 16);
    EDGE_ASSERT(out + output_size(ctx) <= (uint8_t *)ctx->ioBufferEnd);
    if (!rsx_format(id) && ctx->customFormatInfo.compressOutputCallback) ctx->customFormatInfo.compressOutputCallback(ctx, n, out, id);
    else if (const EdgeGeomVertexStreamDescription *const format = output_format(ctx, id)) ps3dkEdgeGeomPack(ctx, format, out, n);
    ctx->compressedVertexes = out;
    ctx->freePtr = out + output_size(ctx);
    return out;
}

void edgeGeomOutputVertexes(EdgeGeomSpuContext *ctx, EdgeGeomAllocationInfo *info, EdgeGeomLocation *where)
{
    const uint32_t size = output_size(ctx);
    place(info, size, where);
    put(ctx->compressedVertexes, where->ea, size, ctx->outputDmaTag);
}

void edgeGeomBeginCommandBufferHole(EdgeGeomSpuContext *ctx, CellGcmContextData *gcm, uint32_t ea, EdgeGeomAllocationInfo *infos,
                                    uint32_t count)
{
    const Hole hole = hole_of(ctx, ea);
    get(hole.before, ea, hole.size, ctx->inputDmaTag);
    memset(hole.commands, 0, hole.size);        // a word of 0 does nothing
    gcm->begin = gcm->current = (uint32_t *)hole.commands;
    gcm->end = (uint32_t *)(hole.commands + hole.size);
    gcm->callback = nullptr;
    for (uint32_t i = 0; i < count; ++i)
        if (infos[i].rsxLabelEa && infos[i].isVertexData) {
            // There were other vertexes at the same addresses before.
            cellGcmSetInvalidateVertexCache(gcm);
            break;
        }
}

void edgeGeomSetVertexDataArrays(EdgeGeomSpuContext *ctx, CellGcmContextData *gcm, EdgeGeomLocation *where)
{
    const uint32_t id = ctx->spuConfigInfo.outputVertexFormatId;
    if (!rsx_format(id) && ctx->customFormatInfo.setVertexDataArraysCallback) {
        ctx->customFormatInfo.setVertexDataArraysCallback(ctx, id, gcm, where->location, where->offset);
        return;
    }
    const EdgeGeomVertexStreamDescription *const format = output_format(ctx, id);
    if (!format) return;
    attributes(format, nullptr, [=](const Attribute &a) {
        cellGcmSetVertexDataArray(gcm, a.block->vertexProgramSlotIndex, 0, format->stride, a.block->componentCount, a.block->format,
                                  where->location, where->offset + a.block->offset);
    });
}

void edgeGeomEndCommandBufferHole(EdgeGeomSpuContext *ctx, CellGcmContextData *gcm, uint32_t ea, EdgeGeomAllocationInfo *infos,
                                  uint32_t count)
{
    // The RSX gives memory of a ring back when it has drawn.
    for (uint32_t i = 0; i < count; ++i)
        if (infos[i].rsxLabelEa) cellGcmSetWriteBackEndLabel(gcm, (uint8_t)(infos[i].rsxLabelEa >> 4), infos[i].endEa);

    const Hole hole = hole_of(ctx, ea);
    const uint32_t tag = ctx->outputDmaTag;
    wait(ctx->inputDmaTag);
    if (hole.size == 0) return;
    // At the start of the hole and of each line is a jump to itself that stops the
    // RSX.  They stay until all else is there, and go from the last to the first.
    uint32_t last = 0;
    for (uint32_t at = 0; at < hole.size; at += 128 - ((ea + at) & 127)) {
        uint32_t *const now = (uint32_t *)(hole.commands + at), *const old = (uint32_t *)(hole.before + at);
        const uint32_t word = *now;
        *now = *old;
        *old = word;
        last = at;
    }
    mfc_putf(hole.commands, ea, hole.size, tag, 0, 0);
    for (uint32_t at = last;; at = at > 128 ? at - 128 : 0) {
        mfc_putf(hole.before + at, ea + at, 4, tag, 0, 0);
        if (at == 0) break;
    }
    ctx->freePtr = round_up(ctx->freePtr, 128) + 2 * hole.lines;
}

} // extern "C"
