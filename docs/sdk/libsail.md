# libsail (cellSail): media player framework

| Property | Value |
|---|---|
| Header | `<cell/sail.h>` (parts under `<cell/sail/>`) |
| Stub archive | `libsail_stub.a` |
| Module | `CELL_SYSMODULE_SAIL` (0x001d) |
| Entry points | 119 |
| Sample | `samples/codec/hello-ppu-sail` |

cellSail plays a stream from start to end: it reads, demultiplexes, decodes and
synchronises, and hands finished sound and pictures to your program.

```
CellSailPlayer
 ├── CellSailDescriptor      one stream: its type, its URI, the chosen tracks
 ├── CellSailSource          where bytes come from (the player has a file source)
 ├── CellSailSoundAdapter    you pull decoded sound from it
 ├── CellSailGraphicsAdapter you pull decoded pictures from it
 ├── CellSailRendererAudio / CellSailRendererVideo   the player pushes to you instead
 └── CellSailAuReceiver      undecoded access units
```

`CellSailMp4Movie` and `CellSailAviMovie` answer questions about those file
formats. `CellSailFuture` is a wait object for one asynchronous result.

## Order of calls

1. Load the module, then `cellSailMemAllocatorInitialize` with your allocate
   and free callbacks. Allocation gets `(arg, alignment, size)`.
2. `cellSailPlayerInitialize2(player, allocator, callback, arg, attribute, resource)`.
   The attribute gives the preset and the largest number of audio, video and
   user streams. `resource.pSpurs` may be null: the player does not need a
   SPURS instance from you.
3. `cellSailPlayerSetParameter(player, CELL_SAIL_PARAMETER_*, value0, value1)`
   for anything you want to change.
4. Attach an adapter or renderer for every stream the attribute allows:
   `cellSailPlayerSetSoundAdapter`, `cellSailPlayerSetGraphicsAdapter`,
   `cellSailPlayerSetRendererAudio` / `Video`, `cellSailPlayerSetAuReceiver`.
   Without them `cellSailPlayerBoot` returns `CELL_SAIL_ERROR_INVALID_STATE`.
5. `cellSailPlayerBoot(player, userParam)` and wait for its event.
6. `cellSailPlayerCreateDescriptor(player, streamType, mediaInfo, "x-cell-fs://...", &descriptor)`,
   `cellSailPlayerAddDescriptor`, then `OpenStream`, `OpenEsAudio` / `OpenEsVideo`
   and `Start`.
7. `Stop`, `CloseEs...`, `CloseStream`, then `cellSailPlayerFinalize`.

## Asynchronous calls

A call whose last parameter is `uint64_t userParam` only starts the work. The
result comes to the callback as:

| Event field | Value |
|---|---|
| `event.u32x2.major` | `CELL_SAIL_EVENT_PLAYER_CALL_COMPLETED` |
| `event.u32x2.minor` | which call, `CELL_SAIL_PLAYER_CALL_*` |
| `arg0` | the result |
| `arg1` | the `userParam` you passed |

`CELL_SAIL_EVENT_PLAYER_STATE_CHANGED` carries the new state in `arg0`.

## LP64 programs

Structure members that hold pointers are 32 bits wide in both data models.
Functions that return a pointer through a parameter write 32 bits too, so in an
LP64 program declare the variable with `ATTRIBUTE_PRXPTR`:

```c
CellSailDescriptor *descriptor ATTRIBUTE_PRXPTR = NULL;
cellSailPlayerCreateDescriptor(&player, CELL_SAIL_STREAM_MP4, NULL, uri, &descriptor);
```

## Moving from v0.38.0 headers

The player functions had wrong parameter lists up to v0.38.0, so calls compiled
and passed the wrong values. They are now correct, and code that called them
has to be changed to match. Also:

- `CELL_SAIL_4CC` put the characters in the wrong order, which made every
  `CELL_SAIL_MP4_*` type code wrong.
- The player functions that no library exports are gone (`cellSailPlayerAddSource`,
  `cellSailPlayerSetLoop`, `cellSailPlayerGetState` and others), and so is
  `<cell/sail/source_check.h>`. Programs that used them could not link.

## Errors

`CELL_SAIL_ERROR_*` in `<cell/sail/common.h>`, `0x80610701` to `0x806107FF`.

## What is checked

`tests/sdk/firmware-prototypes-test.sh` pins the corrected declarations and
`tests/sdk/sail-record-layout-test.sh` the structures. The sample boots a
player, reads a parameter back and makes a descriptor (RPCS3, ILP32 and LP64).
It does not play a stream. It passes in both data models in RPCS3, and on a PS3
in ILP32.
