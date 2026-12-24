# Geometry on the SPU (`libedgegeom`)

`<edge/geom/edgegeom.h>` prepares the vertexes and triangles of a model on an SPU
before the RSX draws them.  It can

- unpack vertexes from small formats,
- add blend shapes,
- skin with up to four matrices for each vertex,
- drop triangles that cannot be seen: outside the view, back faces, those that
  cover no pixel, and those behind an occluder,
- pack the vertexes again, put them into memory, and write the commands that draw
  them into the command buffer.

Use it when the RSX has too many vertexes to work on, or for skinned models that
are drawn more than once in a frame: the skinning is then done once.  For small
static models it is only more work.

The sample `samples/spu/hello-edge-geom` does all steps but blend shapes and
occluders, and checks the result.

## A job

A job works on one part of a model, as large as fits into local store: some
hundred to about two thousand vertexes.  Parts do not depend on each other, so
several SPUs can work on one model.

```cpp
EdgeGeomSpuContext ctx;
edgeGeomInitialize(&ctx, &config, scratch, sizeof scratch, io, sizeof io, tag, &viewport, &local_to_world, &formats);

edgeGeomDecompressVertexes(&ctx, vertexes, 0);
edgeGeomProcessBlendShapes(&ctx, number_of_shapes, shapes_ea);
edgeGeomSkinVertexes(&ctx, matrices, number_of_matrices, weights);
edgeGeomDecompressIndexes(&ctx, indexes);
uint32_t left = edgeGeomCullTriangles(&ctx, EDGE_GEOM_CULL_BACKFACES_AND_FRUSTUM);

EdgeGeomAllocationInfo memory;
EdgeGeomLocation index_place, vertex_place;
if (edgeGeomAllocateOutputSpace(&ctx, output_ea, edgeGeomCalculateDefaultOutputSize(&ctx, left), &memory, spu_id)) {
    edgeGeomOutputIndexes(&ctx, left, &memory, &index_place);
    edgeGeomCompressVertexes(&ctx);
    edgeGeomOutputVertexes(&ctx, &memory, &vertex_place);

    CellGcmContextData gcm;
    edgeGeomBeginCommandBufferHole(&ctx, &gcm, hole_ea, &memory, 1);
    edgeGeomSetVertexDataArrays(&ctx, &gcm, &vertex_place);
    cellGcmSetDrawIndexArray(&gcm, CELL_GCM_PRIMITIVE_TRIANGLES, left, CELL_GCM_DRAW_INDEX_ARRAY_TYPE_16,
                             index_place.location, index_place.offset);
    edgeGeomEndCommandBufferHole(&ctx, &gcm, hole_ea, &memory, 1);
}
edgeGeomFinalize(&ctx);
```

Link `-ledgegeom -lgcm_spu`.  Steps that are not needed can be left out.

`output_ea` is the address of an `EdgeGeomOutputBufferInfo`, or the address for the
output plus `EDGE_GEOM_DIRECT_OUTPUT_TO_LOCAL_MEMORY` or `_MAIN_MEMORY`.  If the
output does not fit, the function returns false and the commands must still be
written, or the RSX waits at the hole for ever: begin the hole and end it without
a draw.

## Time

Measured on the PS3 for one SPU, from `samples/spu/hello-edge-geom` (825 vertexes, 1536
triangles, 3 bones for a vertex):

| | SPU cycles |
|---|---|
| unpack a vertex | 25 |
| skin a vertex | 96 |
| pack a vertex | 47 |
| cull a triangle | 64 |

The whole job takes 76 microseconds.  The model of `samples/spu/hello-edge-geomtool`, 30720
triangles in 13 parts with compressed indexes and a blend shape, takes 2.0 ms on one SPU.

## Local store

There are two buffers.

**Scratch** holds the uniform tables: four floats for each vertex and attribute.
Its size is `tables * round_up(vertexes, 8) * 16` bytes.  Culling, blend shapes
and occluders need one more table than there are attributes; set
`EDGE_GEOM_FLAG_INCLUDES_EXTRA_UNIFORM_TABLE` for it.
`flagsAndUniformTableCount` holds the number of all tables minus one.

**I/O** holds the input and then the output.  Memory is freed from the end to the
start, so the input must lie in this order, each part aligned to 16 bytes:

1. the description of the output format
2. indexes
3. skinning matrices
4. skinning weights
5. vertexes
6. all that `edgeGeomInitialize` copies: viewport, matrix, configuration

`edgeGeomValidateBufferOrder` returns 0 for a good order.

## Models from a tool (`libedgegeomtool`)

The job reads vertexes, indexes and weights in formats of its own, and a model must be
cut into parts that fit into local store.  `libedgegeomtool` does this.  It is a C++17
library for tools on a computer, and for the PPU.

`<edge/libedgegeomtool/libedgegeomtool_wrap.h>` does it with one call:

```cpp
EdgeGeomScene scene = { ... };          // floats, triangles, matrices and weights, blend shapes
EdgeGeomSegmentFormat format = { ... }; // the formats for the SPU and the RSX
edgeGeomMergeIdenticalVertexes(scene);

EdgeGeomSegment *segments;
uint32_t count;
edgeGeomPartitionSceneIntoSegments(scene, format, &segments, &count);
// Write them into a file of the program.
for (uint32_t i = 0; i < count; ++i) edgeGeomFreeSegmentData(segments[i]);
edgeGeomFree(segments);
```

Each segment has all that one job needs, as the PS3 reads it: the configuration, the
compressed indexes, vertexes, weights, the two ranges of matrices, blend shapes, the
descriptions of the formats, and the sizes of the I/O and scratch buffers.  A segment has
one material.  I/O, scratch and the data of the program together need 128 KB at most, and
there are at most 2048 vertexes.

`<edge/libedgegeomtool/libedgegeomtool.h>` has the single steps, for tools that cut or
store models in another way.

| For | Use |
|---|---|
| a program for the PPU | `-ledgegeomtool`; useful for tests and generated models |
| a tool on Windows or Linux | the sources in `$PS3DK/share/edgegeomtool`, with any C++17 compiler |

```cmake
add_subdirectory($ENV{PS3DK}/share/edgegeomtool edgegeomtool)
target_link_libraries(my-tool PRIVATE edgegeomtool)
```

How to choose:

- **Compressed indexes** need some SPU time, but little memory: about 1.4 bytes for each
  triangle of a regular surface in a good order, instead of 6.  In a bad order it is 5.
- **The order of triangles.**  `edgeGeomKCacheOptimizer` is fast.
  `edgeGeomKCacheOptimizerHillclimber` tries many orders, and takes as many times longer
  as `m_numIterations` says.  The call for a whole model uses it with 20.
- **Fixed point positions** are small, but all vertexes of a part must lie within the range
  of the integer bits.  The library stops with a message if they do not.
- **Attributes that no job changes**, such as texture coordinates, can go to the RSX
  directly: `m_rsxOnlyVertexFormat`.  They keep the order of the other vertexes.
- **Many blend shapes.**  The job fetches the list of all blend shapes first, 16 bytes
  for each, also if none of them moves the part.  The call for a whole model counts them
  all.  `edgeGeomPartitioner` does not know their number and leaves room for 64.

A wrong argument prints a message and stops the program, also in release builds: a wrong
buffer would only be seen much later, as an SPU that stops.

**Many parts in one command buffer.**  If the PPU leaves the holes for all parts before
the SPUs start, reserve the room for all of them first, with one
`cellGcmReserveMethodSize`.  Otherwise the command buffer can start again between two
holes: then the PPU waits for the RSX, the RSX waits at the first hole, and the SPU that
would fill it does not run yet.

The sample `samples/spu/hello-edge-geomtool` makes a model, cuts it up and draws the
parts, and compares the picture with a plain calculation.

## Formats

`inputVertexFormatId` and `outputVertexFormatId` are a number from
`EDGE_GEOM_SPU_VERTEX_FORMAT_` and `EDGE_GEOM_RSX_VERTEX_FORMAT_`, or 255 for a
format of the program.  That one is given in `EdgeGeomCustomVertexFormatInfo`:

- as an `EdgeGeomVertexStreamDescription`, which is data and can come with the
  model.  Its first block is at byte 8, inside of `sizeof` the structure; or
- as functions, written with the macros of `<edge/geom/edgegeom_decompress.h>` and
  `<edge/geom/edgegeom_compress.h>`.

Attributes with a number of their own from 17 on go through the job unchanged,
except that a blend shape can move them.

Two formats are for the input only.  `UNIT_VECTOR` has 24 bits for a vector of
length 1.  `FIXED_POINT` has its own number of bits for each component; the
offsets that are added to it are four `int32_t` for each attribute, in units of
the last bit.

## Skinning

`skinningMatrixFormat` says how the matrices lie in memory.  Weights are eight
bytes for each vertex: four pairs of weight and matrix, in which the weights add
up to 255.

| Flavor | Normal, tangent, binormal |
|---|---|
| `NO_SCALING` | turned; blended between matrices they get shorter than 1 |
| `UNIFORM_SCALING` | also brought to length 1 |
| `NON_UNIFORM_SCALING` | also right when a matrix scales x, y and z differently |

With `NO_SCALING`, normalize in the vertex program or call
`edgeGeomNormalizeUniformTable`.

## Culling

`EdgeGeomViewportInfo` must have the same values as the calls of
`cellGcmSetViewport`, `cellGcmSetScissor` and `cellGcmSetSurface` that the RSX
draws with.  A wrong scale or multisampling mode drops triangles that should be
seen.  `indexesFlavorAndSkinningFlavor` says which side is the front, as
`cellGcmSetFrontFace` does.

A triangle is kept if it is not certain that it cannot be seen.

## The hole in the command buffer

The PPU leaves `16 * commandBufferHoleSize` bytes free in the command buffer,
aligned to 16 bytes.  At the start of the hole, and at each multiple of 128 bytes
in it, it writes a jump to the same place (`0x20000000 | offset`), so that the RSX
waits there.  The SPU replaces the jumps last, from the end to the start.  Words
that are not used become 0, which does nothing.

The sample leaves 384 bytes for two attributes and 4608 indexes.  More attributes
and indexes need more.  Round up generously: the commands that are not used cost
nothing, but if the hole is too small the SPU program crashes.

If an SPU job fails, write 0 over the jumps from the PPU.  Else the RSX, and with
it the program, hangs.

## Output memory

`EdgeGeomOutputBufferInfo` describes a buffer that all SPUs share and one ring for
each of six SPUs.  A buffer with `startEa == endEa` does not exist.

- **Shared**: the PPU sets `currentEa` back for each frame, when the RSX has drawn
  the old one.  `failedAllocSize` is the memory that was missing.
- **Ring**: the RSX writes to a label how far it is, and the SPU uses that memory
  again.  Set the label to `endEa` and `cachedFree` to 0 at the start.  If the ring
  is full, the SPU waits; with a shared buffer it takes that one instead.

Use one allocation for a job.
