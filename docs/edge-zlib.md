# Compression on the SPUs (`libedgezlib`)

`<edge/zlib/edgezlib_ppu.h>` compresses and decompresses on SPURS tasks, while
the PPU does other work.  Use it to unpack assets while a level loads or
streams.  For a few small files, zlib on the PPU is simpler.

## Data

The data is raw deflate data (RFC 1951) in segments of at most 64 KB; 64 KB that
do not compress get up to 0x10300 bytes, which the inflate task accepts.  There is no zlib or gzip header: skip the two bytes of a zlib
stream, or make raw data with `deflateInit2(..., -15, ...)`.  Split larger files
into segments that are compressed on their own; several SPUs can then work on
one file.

## PPU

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

Link `-ledgezlib -lspurs_stub -lsync_stub`.  The deflate functions have the same
form.  Addresses of data may have any alignment; a counter is aligned to 4.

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
from main memory to main memory (`edgeZlibFetchAnd...`), and adding to the
queues.  Link `-ledgezlib`, and `-lspurs -lsync` for the queues.  The decoder
keeps 8 KB of tables, the encoder 82 KB.

Sample: `samples/spurs/edge-zlib-queue`.
