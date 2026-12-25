# Kept vectors in vectorised loops (GCC patches ppu 0103 and 0104, spu 0056 and 0057)

The Cell's PPU and SPU load whole aligned vectors.  For an unaligned array GCC
combines two of them, and may keep the second one for the next iteration.
`loops.h` has four loops at -O3 where GCC 16.1 did that, or moved loads before
stores, although it was wrong:

| Loop | Reads | Patch |
|---|---|---|
| `gap` | 4 elements of every 16 | ppu 0103, spu 0056 |
| `splat` | one element for a group of 4 | ppu 0082, spu 0056 |
| `store` | elements that the iteration before stored | ppu 0103, spu 0056 |
| `order` | elements that earlier iterations stored (GCC PR127407) | ppu 0104, spu 0057 |

Each loop runs on the PPU, in both data models, and in an SPU thread, at every
alignment of the array it loads.  The results are checked through `volatile`
pointers, so that the checks are not vectorised.

Pass: exit 0 and `VECT_KEPT_OK checks=8`.

The v0.39.0 compilers fail 6 of the 8 in both data models (RPCS3): `gap` and
`order` on the PPU, all four on the SPU.  `splat` is right on the PPU since patch
0082.  No loop is known where `store` goes wrong on the PPU; it is there as a
guard.
