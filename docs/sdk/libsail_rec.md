# libsail_rec (cellSail recorder): recording and muxing

| Property | Value |
|---|---|
| Header | `<cell/sail_rec.h>` |
| Stub archives | `libsail_rec_stub.a` and `libsail_stub.a` |
| Modules | `CELL_SYSMODULE_SAIL` (0x001d), then `CELL_SYSMODULE_SAIL_REC` (0xf034) |
| Entry points | 58 |
| Sample | `samples/codec/hello-ppu-sail-rec` |

The recorder is the player turned round: it takes sound and pictures from your
program, encodes them and writes a file.

| Part | What it does |
|---|---|
| `CellSailRecorder` | runs the recording |
| `CellSailFeederAudio`, `CellSailFeederVideo` | callbacks that hand out captured sound and pictures |
| `CellSailProfile` | stream format and encoder settings |
| `CellSailVideoConverter` | picture format conversion |
| `CellSailComposer` | callbacks that write a container format of your own |

## Order of calls

1. Load both modules, set up the allocator, and start a SPURS instance.
2. `cellSailRecorderInitialize(recorder, allocator, callback, arg, attribute, resource)`.
   Set `thisSize` in the attribute and the resource, and point
   `resource.pSpurs` at the SPURS instance. Unlike the player, the recorder
   returns `CELL_SAIL_ERROR_INVALID_ARG` without one.
3. `cellSailFeederAudioInitialize` and `cellSailFeederVideoInitialize`, then
   `cellSailRecorderSetFeederAudio` / `Video`. Every callback must be set, and
   the attribute should be null: each attribute value we tried was refused.
4. Optional: `cellSailComposerInitialize(composer, callbacks, arg)` and
   `cellSailRecorderRegisterComposer` for a `CELL_SAIL_STREAM_USER_DEFINED_0`
   stream.
5. `cellSailRecorderBoot(recorder, userParam)` and wait for its event.
6. `cellSailRecorderCreateProfile`, set the stream parameters,
   `cellSailRecorderOpenStream`, then `Start`.
7. `Stop`, `CloseStream`, `cellSailRecorderFinalize`, then the feeders, the
   composer and SPURS.

Asynchronous results arrive as described in [libsail](libsail.md), with
`CELL_SAIL_EVENT_RECORDER_CALL_COMPLETED` and `CELL_SAIL_RECORDER_CALL_*`.

## Composer

`open`, `close`, `start` and `stop` callbacks return nothing: report their
result with `cellSailComposerNotifyCallCompleted`. When an encoded unit is
ready the recorder calls `pEsAudioAuOut` or `pEsVideoAuOut`; take the unit with
`cellSailComposerTryGetEsAudioAu` / `VideoAu` and give it back with
`cellSailComposerReleaseEsAudioAu` / `VideoAu`.

## Moving from v0.38.0 headers

The recorder and composer functions had wrong parameter lists up to v0.38.0.
The composer functions that no library exports are gone (the
`Set...Parameter` and encoder callback functions); programs that used them
could not link.

Four more are gone although the library exports them:
`cellSailComposerGetEsUserAu`, `cellSailComposerTryGetEsUserAu`,
`cellSailComposerGetEsUserParameter` and `cellSailComposerGetStreamParameter`.
Their parameters are not confirmed. The old declarations had the same form as
the audio and video ones, which was wrong, so a call could have passed wrong
values. A program that used one no longer compiles.

## What is checked

`tests/sdk/firmware-prototypes-test.sh` pins the corrected declarations. The
sample boots a recorder with feeders and a composer (RPCS3, ILP32 and LP64). It
does not record a stream. It also passes on a PS3 (ILP32).
