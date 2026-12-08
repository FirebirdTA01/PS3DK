# hello-ppu-gcm-measure

Command segments sized exactly with `cellGcm<X>MeasureSize`, written, then
`CALL`ed.

Each of 32 rounds builds one frame as a separate command segment in main
memory: surface, colour mask, viewport, scissor, vertex and fragment program,
clear colour and clear, vertex-cache invalidate, two vertex arrays, a quad
draw of one to four cells, a back-end label and a `RETURN`. The segment's
size is the sum of the commands' `MeasureSize`, and the segment gets exactly
that many words, followed by guard words. It is written through a context
whose `end` is the measured size and whose callback records any call.

Each round checks that:

- the context ends exactly at the measured size;
- the callback never ran;
- the guard words after the segment are untouched;
- after the main command buffer `CALL`s the segment, every pixel of the 64x64
  target is right (the drawn cells in that round's colours, the rest the clear
  colour).

It prints `MEASURE_SAMPLE_OK`, or `MEASURE_SAMPLE_FAIL` with the first
problems. Every GPU wait has a two-second deadline.

`cellGcm<X>Measure(ctx, ...)` advances `ctx->current` by the words
`cellGcm<X>(ctx, ...)` would write, without writing them or calling the
context callback, and `cellGcm<X>MeasureSize(n, ...)` returns `n` plus that
count (`<cell/gcm/gcm_measure.h>` for the fixed-size commands and
`<cell/gcm/gcm_measure_variable.h>` for the rest, both included by `<cell/gcm.h>`).

Measured on a retail PS3 slim and in RPCS3 (2026-12-08): `MEASURE_SAMPLE_OK`
(32 rounds, every segment exactly its measured 122 words, no bad pixels).
