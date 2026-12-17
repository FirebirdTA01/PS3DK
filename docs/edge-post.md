# Picture filters on the SPU (`libedgepost`)

`libedgepost` filters whole pictures on the SPUs: glow, depth of field, motion blur,
tone mapping and similar work that the RSX would otherwise do after drawing.  It has
two parts that can be used alone:

- **Pixel functions** (`<edge/post/edgepost_spu.h>`) work on rows of pixels in local
  store.  They use no DMA and no SPURS.
- **The tile framework** (`<edge/post/edgepost_ppu.h>` and
  `<edge/post/edgepost_framework_spu.h>`) cuts pictures in tiles, moves them through
  local store and shares the work between any number of SPUs.

Link `-ledgepost` on the SPU and, for the framework, on the PPU.  The sample
`samples/spu/hello-edge-post` makes a glow with six stages.

## Stages and workloads

A **stage** is one filter with up to four pictures.  All of them are cut in the same
number of tiles, so an input of half the size has tiles of half the size.  A
**workload** is an array of stages that run one after the other.

On the PPU:

```cpp
#include <edge/post/edgepost_ppu.h>

static EdgePostProcessStage stage;          // aligned by its type
static EdgePostWorkload workload;

const EdgePostImage images[] = {
    EdgePostImage(kEdgePostOutputTile, out, 1280, 720, 4),         // the first one gives the tile size
    EdgePostImage(kEdgePostInputTile, in, 1280, 720, 4, 4, 0),     // 4 pixels more on the left and right
};
edgePostSetupStage(&stage, images, 2);
edgePostInitializeWorkload(&workload, &stage, 1);
// start the SPUs, then
edgePostStallForWorkload(&workload);
```

On each SPU, in a thread, a SPURS task or a job:

```cpp
EdgePostSpuConfig config = {};
config.heapStart = heap;                    // the size that edgePostSetupStage got
config.heapSize = sizeof heap;              // EDGEPOST_DEFAULT_HEAP_SIZE if it got none
config.controlDmaTag = 1;
config.inputDmaTag = 2;
config.outputDmaTag = 3;
config.stageEnterCallback = enter;          // returns the function for the tiles
edgePostSetSpuConfig(&config);
while (edgePostRunWorkload(workload_ea) == EDGEPOST_WORKLOAD_IDLE) {}
```

The function for the tiles gets an `EdgePostTileInfo`.  `tiles[i]` is the first pixel of
picture `i` inside its border; one row is `width + 2 * borderWidth` pixels.

- A **border** is what a filter reads around a tile.  At the edge of the picture it
  repeats the last pixel.  It cannot be larger than a tile.
- The bytes of a tile's row, of a border and the pitch are multiples of 16.  Set
  `m_pitch` for a picture with longer rows.
- A **scratch** picture is memory for one tile and is never transferred.
- With its border, a tile has at most 16384 bytes in a row and 2048 rows, or 682 rows if
  it has a border on the left and right.
- `edgePostSetupStage` takes the first tile size that divides all pictures, fits in
  the heap and keeps these limits.  The default sizes suit 1280x720 and its halves.  Give your own list for
  other pictures.  If none fits, the stage has no tiles and is left out.
- Parameters and code of a stage are loaded before its first tile.  Code must not
  depend on its address.
- With `EDGE_POST_WRITE_RSX_LABEL` in `flags`, `rsxLabelValue` is written to
  `rsxLabelAddress` when the stage is done, so that the RSX can wait for it.
- `edgePostRunWorkload` returns `EDGEPOST_WORKLOAD_IDLE` when other SPUs have the last
  tiles of a stage, and `EDGEPOST_WORKLOAD_PREEMPTED` after `pollCallback` returned
  something else than 0.  Call it again to go on.

The glow of `samples/spu/hello-edge-post`, six stages over a picture of 1280x720, takes
23.2 ms on one SPU of the PS3 and 6.3 ms on four.

## Pictures in tiled memory

A render target in main memory should be in a tiled region (`cellGcmSetTileInfo`), or the
RSX draws to it slowly.  In a region the pixels have another order in memory.  The RSX
hides it, the SPUs see it.

**When to use it:** for a picture that the RSX draws to main memory and SPUs read, or the
other way round.  Pictures that only SPUs use are better in rows: they can have borders and
any tile size, and need no work for the order.

```cpp
// region: where the tiled region starts; bank: as in cellGcmSetTileInfo
EdgePostImage in = edgePostMakeRsxTiledImage(kEdgePostInputTile, region, picture, bank, 1280, 704);
in.m_pitch = pitch;         // only if the region is wider than cellGcmGetTiledPitchSize(1280 * 4)
```

- The width is a multiple of 128 pixels and the height of 64, with 4 bytes for a pixel.
  For 720 rows let the region have 768.  The picture starts at a multiple of 128 pixels and
  64 rows of the region.
- Tiles are always 128 x 64 pixels without a border, so all pictures of the stage are cut
  in that number of tiles.
- The library finds the tiles in the region.  The 32 KB of a tile come in the order of the
  RSX: call `edgePostDetileFBTile` before the work and `edgePostTileFBTile` after it, each
  from one buffer to another.  A scratch picture is a place for the second one.
- For a filter with a border, first copy the picture to rows with one stage.
- Set up the region without compression: the SPUs cannot read compressed pixels.
- `edgePostSetTileConfiguration` and `edgePostLinearToTileAddress` are for programs that
  do their own transfers.

One picture of 1152x576 pixels takes 4.3 ms on one SPU and 1.2 ms on four from region to
region, and 0.85 ms on four between a region and rows (measured on the PS3, with a simple
filter).

The sample `samples/spu/hello-edge-tiled` goes from region to region, and from and to rows.

## Pixel functions

| Header | Functions |
|---|---|
| `edgepost_convert.h` | between argb8, fx16, half floats, floats, three formats of luminance and chroma; depth to floats |
| `edgepost_rops.h`, `edgepost_mask.h` | multiply, add, blend, premultiply, combine, mask |
| `edgepost_resample.h` | half and double size |
| `edgepost_spu.h` | Gauss filters over 7 pixels or rows, copy; includes the others |
| `edgepost_bloom.h` | bright parts, average luminance, tone mapping |
| `edgepost_dof.h` | depth of field and its fuzziness |
| `edgepost_motionblur.h` | blur along a vector for each pixel |
| `edgepost_ilr.h` | lens reflections, dark corners |
| `edgepost_rsxtile.h` | order of pixels and addresses in tiled RSX memory |

Addresses are multiples of 16.  `fx16` has four halfwords, 2048 is 1.0.  Pixels are in
the order a, r, g, b.  Each header says how many pixels a call takes and which border
it reads.

**Fuzziness is not always a float.**  `edgePostExtractNearFuzziness` makes floats.
`edgePostExtractFarFuzziness` makes unsigned words, 0 to `0xffffffff` for 0 to 1, and
`edgePostDof` expects these words in place of the alpha of its input.  Convert your own
floats with `spu_convtu(x, 32)`.

## Antialiasing (MLAA)

Morphological antialiasing smooths the outlines of a finished picture.  It looks for the
steps in an outline and mixes the pixels beside them as if the outline were a straight
line.  It needs only the colors, so it also works on cut-out textures, and it costs no
RSX time.  It cannot bring back what is thinner than a pixel.

**When to use it:** instead of 2x or 4x multisampling, if the RSX is busy and SPUs are
free.  Run it after the 3D scene and before text and menus, or their letters get round
corners.

The work is done by SPURS tasks, one or more for a picture:

```cpp
#include <edge/post/edgepost_mlaa_handler_ppu.h>    // link with edgepost, spurs_stub and gcm_sys

static const uint8_t priorities[8] = { 1, 1, 1, 1, 0, 0, 0, 0 };
const size_t size = EDGE_POST_MLAA_HANDLER_SPU_BUFFER_SIZE(4);
void *memory = memalign(EDGE_POST_MLAA_HANDLER_BUFFER_ALIGN, size);
EdgePostMlaaContext context;
edgePostMlaaInitializeContext(&context, 4, spurs, priorities, 0, memory, size);

// for each picture
edgePostMlaaPrepareWithRelativeThreshold(&context, picture, picture, 1280, 720, 1280 * 4, 10, 0x59,
                                         EDGE_POST_MLAA_MODE_ENABLED, 0);
edgePostMlaaKickTasks(&context);        // also from the handler of an RSX user command
edgePostMlaaWait(&context);             // or let the RSX wait for a label

edgePostMlaaDestroyContext(&context);
```

- The picture is in main memory, up to 1920x1920, a, r, g, b bytes; alpha is kept.  The
  width and the pitch are multiples of 128 pixels.  **The target needs whole blocks of 128
  rows: 768 rows for 720, 1152 for 1080.**  The source needs only its own rows.  With
  `EDGE_POST_MLAA_MODE_TRANSPOSE_64` these are 64 pixels and rows, and it is slower.
- **Thresholds.**  Two pixels have an edge between them if a color differs by more than
  the smaller of their two thresholds.  A pixel's threshold is `base`, or its largest
  color * `scale` / 256 if that is more.  `scale` 0 gives one threshold for all.  10 and
  0x59 suit most pictures.  Lower values find more edges and take longer.
- `EDGE_POST_MLAA_MODE_SHOW_EDGES` draws the edges to help you choose: red below a pixel,
  green beside it.
- `EDGE_POST_MLAA_MODE_LOW_QUALITY` leaves edges of one pixel, as in lines at 45 degrees.
- `rsxLabel` in `edgePostMlaaInitializeContext` is a label that gets `rsxLabelValue` at the
  end; 0 for none.
- Prepare and start the next picture when its predecessor's label is written, or after
  `edgePostMlaaWait`.
- More tasks need more free SPUs.  Each keeps 21 KB in `memory` while it sleeps.
- An edge with a step at one end only is smoothed for 8 pixels at most.  It is mostly a
  straight edge that meets another outline.

Time on the PS3, from `samples/spurs/hello-edge-mlaa`; it depends on the number of edges:

| Picture | Tasks | Time |
|---|---|---|
| 1280x720 | 1 | 20.0 ms |
| 1280x720 | 4 | 6.0 ms |
| 1920x1080 | 4 | 12.1 ms |

`edgePostTransposePass` and `edgePostMlaaPass` (`<edge/post/edgepost_mlaa.h>`) are the two
parts for a task of your own, and `edgePostTransposeInPlace`
(`<edge/post/edgepost_inplace_transpose.h>`) turns blocks of a picture in their place.

## Not in the library yet

- pictures in tiled RSX memory as input or output of a stage
- antialiasing with a threshold from alpha (predicated edge detection)
- the direction lock: the functions here do not need one

## Names

All headers have lower-case names.  Programs that include `edgePost.h` or
`edgePost_spu.h` find them on Windows; on Linux, write them in lower case.

## Tests

`tests/sdk/edgepost-pixel-test.sh` compares the pixel functions with plain versions on
the build host.  The sample compares a whole workload, on one and on four SPUs, with
plain code on the PPU.  `tests/sdk/edgemlaa-rows-test.sh` and the sample
`samples/spurs/hello-edge-mlaa` do the same for the antialiasing.
