// All parts of the model, one after the other: fetch, unpack, blend, skin, drop the
// triangles that cannot be seen, pack, output, and write the commands that draw them.
#include <algorithm>

#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <string.h>
#include <sys/spu_thread.h>

#include <edge/geom/edgegeom.h>

#include "../source/job.h"

static Job job;
static Part part;
// Both buffers have exactly the sizes that the tool library calculated.  Behind each of
// them are marks, to see if they are enough.
enum { MARKS = 64, MARK = 0x5a };
static uint8_t memory[LOCAL_STORE + 4 * 128] __attribute__((aligned(128)));

static const uint32_t TAG = 3;

static void wait()
{
    mfc_write_tag_mask(1u << TAG);
    mfc_read_tag_status_all();
}

static uint8_t *place(uint8_t *&end, const Piece &p)
{
    uint8_t *const at = end;
    for (uint32_t done = 0; done < p.size; done += 16384)
        mfc_get(at + done, p.address + done, std::min(p.size - done, uint32_t(16384)), TAG, 0, 0);
    end += p.size;
    return at;
}

static void ticks(uint32_t step, uint32_t &since)
{
    const uint32_t now = spu_readch(SPU_RdDec);
    job.ticks[step] += since - now;
    since = now;
}

static bool marks_left(const uint8_t *at)
{
    for (int i = 0; i < MARKS; ++i)
        if (at[i] != MARK) return false;
    return true;
}

static bool run()
{
    uint8_t *const io = memory, *const scratch = memory + ((part.io_size + MARKS + 127) & ~127u);
    memset(io + part.io_size, MARK, MARKS);
    memset(scratch + part.scratch_size, MARK, MARKS);

    // What is needed last comes first: memory is freed from the end.
    uint8_t *end = io;
    uint8_t *const output_format = place(end, part.output_format);
    uint8_t *const indexes = place(end, part.indexes);
    uint8_t *const matrices = place(end, part.matrices[0]);
    place(end, part.matrices[1]);
    uint8_t *const weights = place(end, part.weights);
    uint8_t *const vertexes = place(end, part.vertexes);
    uint8_t *const input_format = place(end, part.input_format);
    const EdgeGeomSpuConfigInfo *const config = reinterpret_cast<EdgeGeomSpuConfigInfo *>(place(end, part.config));
    EdgeGeomViewportInfo *const viewport = reinterpret_cast<EdgeGeomViewportInfo *>(end);
    EdgeGeomLocalToWorldMatrix *const world = reinterpret_cast<EdgeGeomLocalToWorldMatrix *>(viewport + 1);
    *viewport = job.viewport;
    *world = job.world;
    wait();

    EdgeGeomCustomVertexFormatInfo formats = {};
    formats.inputStreamDescA = reinterpret_cast<EdgeGeomVertexStreamDescription *>(input_format);
    formats.outputStreamDesc = reinterpret_cast<EdgeGeomVertexStreamDescription *>(output_format);

    EdgeGeomSpuContext ctx;
    uint32_t t = spu_readch(SPU_RdDec);
    edgeGeomInitialize(&ctx, config, scratch, part.scratch_size, io, part.io_size, TAG, viewport, world, &formats);
    edgeGeomDecompressVertexes(&ctx, vertexes, nullptr);
    ticks(UNPACK, t);
    edgeGeomProcessBlendShapes(&ctx, part.shape_count, part.shapes);
    ticks(BLEND, t);
    edgeGeomSkinVertexes(&ctx, matrices, (part.matrices[0].size + part.matrices[1].size) / 48, weights);
    ticks(SKIN, t);
    edgeGeomDecompressIndexes(&ctx, indexes);
    const uint32_t left = edgeGeomCullTriangles(&ctx, job.culling, 0, nullptr);
    ticks(CULL, t);

    EdgeGeomAllocationInfo allocation;
    EdgeGeomLocation index_place, vertex_place;
    if (!edgeGeomAllocateOutputSpace(&ctx, job.output, edgeGeomCalculateDefaultOutputSize(&ctx, left), &allocation, 0)) return false;
    edgeGeomOutputIndexes(&ctx, left, &allocation, &index_place);
    edgeGeomCompressVertexes(&ctx);
    edgeGeomOutputVertexes(&ctx, &allocation, &vertex_place);

    CellGcmContextData gcm;
    edgeGeomBeginCommandBufferHole(&ctx, &gcm, part.hole, &allocation, 1);
    edgeGeomSetVertexDataArrays(&ctx, &gcm, &vertex_place);
    if (left)
        cellGcmSetDrawIndexArray(&gcm, CELL_GCM_PRIMITIVE_TRIANGLES, left, CELL_GCM_DRAW_INDEX_ARRAY_TYPE_16, index_place.location,
                                 index_place.offset);
    edgeGeomEndCommandBufferHole(&ctx, &gcm, part.hole, &allocation, 1);
    edgeGeomFinalize(&ctx);
    ticks(PACK, t);
    job.most_commands = std::max(job.most_commands, uint32_t(100 * (gcm.current - gcm.begin) / (gcm.end - gcm.begin)));
    job.triangles_left += left / 3;
    job.written_behind += !marks_left(io + part.io_size) || !marks_left(scratch + part.scratch_size);
    return true;
}

int main(uint64_t job_ea, uint64_t, uint64_t, uint64_t)
{
    spu_writech(SPU_WrDec, 0xffffffff);
    mfc_get(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    uint32_t start = spu_readch(SPU_RdDec);
    bool ok = true;
    for (uint32_t i = 0; i < job.part_count && ok; ++i) {
        mfc_get(&part, job.parts + i * sizeof part, sizeof part, TAG, 0, 0);
        wait();
        ok = part.io_size + part.scratch_size <= LOCAL_STORE && run();
    }
    job.failed = !ok;
    ticks(ALL, start);
    mfc_put(&job, job_ea, sizeof job, TAG, 0, 0);
    wait();
    sys_spu_thread_exit(0);
    return 0;
}
