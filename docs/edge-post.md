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
| `edgepost_rsxtile.h` | order of pixels in tiled RSX memory |

Addresses are multiples of 16.  `fx16` has four halfwords, 2048 is 1.0.  Pixels are in
the order a, r, g, b.  Each header says how many pixels a call takes and which border
it reads.

**Fuzziness is not always a float.**  `edgePostExtractNearFuzziness` makes floats.
`edgePostExtractFarFuzziness` makes unsigned words, 0 to `0xffffffff` for 0 to 1, and
`edgePostDof` expects these words in place of the alpha of its input.  Convert your own
floats with `spu_convtu(x, 32)`.

## Not in the library yet

- pictures in tiled RSX memory as input or output of a stage
- antialiasing (MLAA) and turning a picture in place

## Names

All headers have lower-case names.  Programs that include `edgePost.h` or
`edgePost_spu.h` find them on Windows; on Linux, write them in lower case.

## Tests

`tests/sdk/edgepost-pixel-test.sh` compares the pixel functions with plain versions on
the build host.  The sample compares a whole workload, on one and on four SPUs, with
plain code on the PPU.
