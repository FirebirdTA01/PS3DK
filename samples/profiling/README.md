# profiling/

[`heterogeneous-workload`](heterogeneous-workload/README.md) cycles
the same checked compute batch between the PPU and up to six persistent SPE
workers, with light and heavy RSX rendering. It demonstrates manual PPU scopes,
per-SPE job telemetry and raw GPU timestamp reports on non-DEX homebrew consoles.
It currently requires the candidate profiler SDK; the raw device readings are
not yet a calibrated system timeline. Profiling can be disabled for comparison.

[`rsx-frame`](rsx-frame/README.md) submits a known draw matrix
(2 vertex x 3 fragment programs, three texture formats, depth / cull / blend
variants, an indexed draw, an instance run, labels in nested scopes) every frame,
requests an RSX frame capture from app code and exits cleanly; its checker
compares the captured frame with an expected table field by field. Hardware and
RPCS3 validation are pending.

`ext-probe`, `overhead-bench` and `spurs-job-zones` compile the profiler's
library sources, so they build only inside the source tree; the release zip
does not include them.

[`spurs-job-zones`](spurs-job-zones/README.md) is a finite candidate
proof of explicit SPU zones inside job-queue jobs. Each job has a distinct lane,
uses the job context's DMA tag, and returns a lane-bound receipt after successful
writer finalization. ON/OFF controls and one/two enabled-SPU configurations are
provided. Its firmware execution and decrementer behavior still require target
validation; a successful build is not that validation.

| Sample | Validates | Status |
|---|---|---|
| [`heterogeneous-workload`](heterogeneous-workload/README.md) | cycles a checked compute batch between PPU and up to six persistent SPE workers, with light and heavy RSX rendering |  |
| [`rsx-frame`](rsx-frame/README.md) | submits a known draw matrix (programs, textures, depth/cull/blend, indexed draw, instances, nested labels) each frame, captures RSX frame from app code and compares against expected table |  |
| [`spurs-job-zones`](spurs-job-zones/README.md) | explicit SPU zones inside SPURS job-queue jobs with distinct lanes, job DMA tag, and lane-bound receipt |  |
| `clock-calibration` | RAW observations of the SPU decrementer and the RSX timestamp, each bracketed between two PPU timebase reads (records only; no calibration claim) |  |
| `clock-calibration-w` | localization probe W / W0: a clock-probe variant (c4 path) on the shared probe harness |  |
| `ext-probe` | the first on-console SPU-lane + RSX-domain probe (design p3.3 E1) |  |
| `launch-marker` | launch-marker probe L: the smallest program on the clock probe's launch path (a single marker + timebase pair) |  |
| `live-read-probe` | live-link hardware gate 0: can an app thread read the profiler's capture file while the target is running |  |
| `overhead-bench` | the portable overhead-bench target driver (Plan A r2 probe design, A-1 to A-4 + D7) |  |
| `wait-observations` | ordinary `pthread` calls with capture-lifecycle only (no manual zones / wait hooks); 32 mutex calls + a distinct mutex, handshaked |  |
