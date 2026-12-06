# hello-ppu-gcm-fp16-helpers

`cellGcmGetFloatToHalf`, `cellGcmGetHalfToFloat` and `cellGcmSwap16Float32`
checked on the PPU (`<cell/gcm.h>`) and on an SPU (`<cell/gcm_spu.h>`), with
the same code (`source/fp16_checks.h`) on both:

- **Documented example conversions.**
  - The mantissa is truncated toward zero, so a float just below 1.0 gives
    `0x3bff`, not `0x3c00`.
  - The smallest normal half is 2^-14 (`0x0400`). Anything smaller, including
    -0.0, gives an unsigned `0x0000`.
  - Magnitudes beyond 65504 clamp to `0x7bff` / `0xfbff`.
- **Round trip.** Every finite half (63488 patterns) goes half → float → half.
  Each comes back unchanged, except -0 and the subnormals, which become
  `0x0000` by design.
- **Swap16Float32.** Checked on 4096 patterns.
- **PPU and SPU agree.** A digest over every half → float result must match
  between the two processors.

No display output. The SPU thread runs the checks, DMAs its result back and
exits. `source/spu_finish.h` then finishes the group:

- **Success** needs the join to report all threads exited and the thread's own
  exit status to read back 0.
- **Releasing** the group and image happens only once the group is known to
  have stopped: after a successful join, or after a successful terminate and
  second join. Otherwise both are left for process teardown.

`tests/sdk/gcm-fp16-sample-spu-test.sh` checks this on the host with injected
faults.

## Output

- `FP16_PPU` / `FP16_SPU`:
  - the example and round-trip counts;
  - swap mismatches;
  - the first failing value;
  - the digest.
- `FP16_SPU finish`: the finish result, join cause, the thread's exit status, and
  `released`. `released=1` means release was attempted once the group was known
  stopped; a failed destroy or close shows in the result instead.
- `GCM_FP16_OK`, or `GCM_FP16_FAIL` with the reason.

## Status

| Run | Result |
|---|---|
| Retail PS3 (2026-12-06) | `GCM_FP16_OK`. PPU and SPU: 0 example mismatches, 63488/63488 round trips, 0 swap mismatches, digest `0x7d97f965` on both. Finish: cause 2, exit status 0, released. |
| RPCS3 | The same, with the same digest. |

`tests/sdk/gcm-fp16-helpers-test.py` checks the three helpers on the host,
exhaustively over every finite half and every finite float.

## Build

```sh
cmake -S samples/gcm/hello-ppu-gcm-fp16-helpers -B "$PS3_BUILD_ROOT/fp16" -DCMAKE_TOOLCHAIN_FILE="$PWD/cmake/ps3-ppu-toolchain.cmake"
cmake --build "$PS3_BUILD_ROOT/fp16" --parallel 2
```
