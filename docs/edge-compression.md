# Compression on the SPUs (`libedgezlib`, `libedgelzo`, `libedgelzma`)

These libraries compress and decompress on SPURS tasks, while the PPU does other
work.  Use them to unpack assets while a level loads or streams.  For a few small
files, zlib on the PPU is simpler.

| Library | Data | Directions | Header |
|---|---|---|---|
| `libedgezlib` | raw deflate (RFC 1951) | both | `<edge/zlib/edgezlib_ppu.h>` |
| `libedgelzo` | LZO1X | both | `<edge/lzo/edgelzo_ppu.h>` |
| `libedgelzma` | raw LZMA | decompression | `<edge/lzma/edgelzma_ppu.h>` |

Speed for one SPU on the PS3 (4 MB of text in segments of 64 KB; LZMA 16 KB):

| | decompress | compress | 16 KB of the text become |
|---|---|---|---|
| deflate | 101 MB/s | 4.4 MB/s (level 6) | 2.2 KB |
| LZO1X | 174 MB/s | 46 MB/s | 4.9 KB |
| LZMA | 23 MB/s | - | 2.1 KB |

This text repeats a lot; other data compresses less.  The two samples print these
times; measure with your own data.  LZO1X suits data that is unpacked every
frame, deflate and LZMA data that is loaded.

## Data

Split files into segments of at most 64 KB that are compressed on their own;
several SPUs can then work on one file.

- **Deflate.**  No zlib or gzip header: skip the two bytes of a zlib stream, or
  make raw data with `deflateInit2(..., -15, ...)`.  64 KB that do not compress
  get up to 0x10300 bytes, which the inflate task accepts.
- **LZO1X.**  As from `lzo1x_1_compress` or `lzo1x_999_compress`, with the end
  marker.  64 KB get at most `kEdgeLzo1xDeflateOutputBufferMaxSize` bytes.
- **LZMA.**  A raw stream, with or without end marker.  The 5 property bytes that
  start an `.lzma` file go into `pProperties`; only the first is used, and
  `lc + lp` is at most 4.  In an `.lzma` file the stream starts after 13 bytes.

## PPU

The three libraries have the same functions, shown here for deflate.  The others
begin with `edgeLzo1x` and `edgeLzma`; LZO has no compression level, and the
LZMA functions take `pProperties, propertiesSize` after the handle.

```cpp
EdgeZlibInflateQHandle queue = edgeZlibCreateInflateQueue(spurs, depth, buffer, size);
CellSpursTaskId task = edgeZlibCreateInflateTask2(taskset, context, queue);   // one for each SPU

counter = segments;
for (...)
    edgeZlibAddInflateQueueElement(queue, in, inSize, out, outSize,
                                   &counter, &eventFlag, 1, kEdgeZlibInflateTask_Inflate);
// wait for the event flag, then: counter is 0, or has its high bit set after an error

edgeZlibRequestInflateTaskExit(queue);      // one for each task
cellSpursJoinTask2(taskset, task, &code);
edgeZlibShutdownInflateQueue(queue);
```

Link `-ledgezlib` (`-ledgelzo`, `-ledgelzma`) `-lspurs_stub -lsync_stub`.  The
deflate functions have the same form.  Addresses of data may have any alignment; a counter is aligned to 4.

Nothing that a task reads or writes may lie on the stack of a PPU thread: the
data, the counter and the size of a deflated segment.  SPUs have no access to
that memory, and the task stops there without a message.  An emulator may
allow it.

- The queue needs `edgeZlibGetInflateQueueSize(depth)` bytes, aligned to 128.
- Each task needs its own context of 3 KB, aligned to 16.  A task keeps its
  stack there while it waits; an idle task costs no SPU time.
- Adding waits while the queue is full; the `Try` form returns `false`.
- `PartialCopyOut` writes only a part of the segment.
- `kEdgeZlibInflateTask_Memcpy` copies a segment that was stored as it is.
- Damaged data, or data of another size than expected, sets the high bit of the
  counter.  Nothing is written then.  Without a counter an error is not seen.

## SPU

`<edge/zlib/edgezlib_spu.h>` has the same work as functions for your own SPU
program: in local store (`edgeZlibInflateRawData`, `edgeZlibDeflateRawData`),
from main memory to main memory (`edgeZlibFetchAnd...`, deflate only), and adding
to the queues.  Link `-ledgezlib`, and `-lspurs -lsync` for the queues.
`<edge/lzo/edgelzo_spu.h>` and `<edge/lzma/edgelzma_spu.h>` are the same for the
other two.  The deflate decoder keeps 8 KB of tables, the encoder 82 KB.

Samples: `samples/spurs/edge-zlib-queue`, `samples/spurs/edge-lz-queue`.
