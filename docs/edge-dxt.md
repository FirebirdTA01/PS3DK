# Texture blocks on the SPU (`libedgedxt`)

`<edge/dxt/edgedxt.h>` compresses and decompresses DXT (S3TC) blocks in an SPU
program.  Use it for textures that the program makes itself: a rendered picture,
a decoded photo or video, a downloaded avatar.  A compressed texture takes 1/8
(DXT1) or 1/4 of the memory, and the RSX reads less for each pixel.  Textures
that are known when you build belong in the build, where a slow encoder can take
its time.

| Format | Bytes for 4x4 pixels | Alpha |
|---|---|---|
| DXT1 | 8 | none, or transparent pixels (`edgeDxtCompress1a`) |
| DXT3 | 16 | 4 bits for each pixel |
| DXT5 | 16 | ramp of 8 values in each block; better for soft edges |

Time for one SPU on the PS3, from `samples/spu/hello-edge-dxt`:

| | SPU cycles for a block | 1024x1024 pixels |
|---|---|---|
| compress DXT1 | 2544 | 52 ms |
| compress DXT1 with transparent pixels | 1457 | 30 ms |
| compress DXT3 | 2578 | 53 ms |
| compress DXT5 | 3227 | 66 ms |
| decompress DXT1, DXT3 | 180 | 3.7 ms |
| decompress DXT5 | 273 | 5.6 ms |

The last column is calculated from the cycles, without transfers.  Rows of blocks
do not depend on each other, so several SPUs can share a texture.

## Use

A call works on one row of blocks, which are four rows of pixels, in local store.
Pixels are A, R, G, B bytes, as in an `A8R8G8B8` surface that is not tiled.

```cpp
#include <edge/dxt/edgedxt.h>

static uint8_t pixels[4 * WIDTH * 4] __attribute__((aligned(16)));
static uint8_t blocks[WIDTH / 4 * 8] __attribute__((aligned(16)));

// get four rows of pixels with DMA, then
edgeDxtCompress1(blocks, pixels, WIDTH * 4, WIDTH / 4);
// put the blocks
```

Link `-ledgedxt`.  The library uses no DMA and no SPURS.

- Pixels and the row stride are aligned to 16 bytes, blocks to their size.  Lower
  bits of an address are ignored, so a wrong alignment gives a wrong picture.
- `edgeDxtCompress1a` makes pixels with `alpha <= alphaTestValue` transparent.
  Such a pixel becomes 0 when it is decompressed, colour included.
- A width or height that is not a multiple of 4 must be filled up.
- The texture formats are `CELL_GCM_TEXTURE_COMPRESSED_DXT1`, `_DXT23` and
  `_DXT45`.  The blocks lie in rows, not swizzled; the pitch is the bytes of a row
  of blocks.
