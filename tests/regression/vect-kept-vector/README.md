# Kept vectors in vectorised loops (GCC patches ppu 0103 and spu 0056, and GCC PR127407)

The Cell's PPU and SPU load whole aligned vectors.  For an unaligned array GCC
combines two of them, and may keep the second one for the next iteration.
`loops.h` has eight loops at -O3 where GCC 16.1 did that, or moved loads before
stores, although it was wrong:

| Loop | Reads | Patch |
|---|---|---|
| `gap` | 4 elements of every 16 | ppu 0103, spu 0056 |
| `splat` | one element for a group of 4 | ppu 0082, spu 0056 |
| `store` | elements that the iteration before stored | ppu 0103, spu 0056 |
| `order` | elements that earlier iterations stored (GCC PR127407) | in the pinned GCC branch commit (once ppu 0104, spu 0057) |
| `rows` | 16 bytes of every 128, of two arrays | ppu 0103, spu 0056 |
| `halves` | 8 shorts of every 64 | ppu 0103, spu 0056 |
| `turn` | elements that the iteration before stored, one vector for each iteration | ppu 0103, spu 0056 |
| `second` | every second element, stored a little further by earlier iterations | ppu 0103, spu 0056 |

`rows` and `halves` are a sum of absolute differences and a sum over a block of a
picture, one vector for each row.

In `turn` and `second` the arrays may overlap, and nothing in the source says so.
GCC normally checks that at run time, but makes no check when one vector is one
iteration, and leaves out the gap at the end of a group.  Both run with every
small distance between the arrays.

Each loop runs on the PPU, in both data models, and in an SPU thread, at every
alignment of the array it loads.  The results are checked through `volatile`
pointers, so that the checks are not vectorised.

Pass: exit 0 and `VECT_KEPT_OK checks=16`.

Of the original twelve checks (the first six loops) the v0.39.0 compilers fail 9 in both data models (RPCS3): `gap`, `order`,
`rows` and `halves` on the PPU, all but `rows` on the SPU, which is not vectorised
there.  `splat` is right on the PPU since patch
0082.  No loop is known where `store` goes wrong on the PPU; it is there as a
guard.

`turn` and `second` were wrong on the PPU and the SPU, in both data models, until
the two conditions for an unknown dependence were added to ppu 0103 and spu 0056
(PS3: exactly these four of the sixteen checks failed before, none after).
