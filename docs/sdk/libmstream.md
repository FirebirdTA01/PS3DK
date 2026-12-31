# `libmstream` — MultiStream audio mixer

`<cell/mstream.h>` declares the MultiStream API: up to 512 streams mixed into
an 8-channel 48 kHz `cellAudio` port, with per-stream volumes, pause, routing
between buses, and buffer callbacks.  The mixing runs on an SPU.  This page
covers the first batch: the 53 system, stream and core calls.

## Archives and initializers

Four static PPU archives, built for both ILP32 and LP64:

| Link | Scheduler | Initializer it defines |
|---|---|---|
| `-lmstreamThreadAT3`, `-lmstreamThreadMP3` | one SPU thread group owned by the library | `cellMSSystemInitSPUThread` |
| `-lmstreamSPURSAT3`, `-lmstreamSPURSMP3` | one task on the application's SPURS instance | `cellMSSystemInitSPURS` |

Each archive defines the other 52 calls and only its own initializer; calling
the other one is a link error.  **The AT3 and MP3 names currently hold the same
archive and play PCM and VAG streams**: the ATRAC3 and MP3 decoders come
with later batches, and the names exist now so link lines need no change then.

**When to use which:**

- **SPU thread** (`cellMSSystemInitSPUThread(memory, config, priority)`):
  the simple choice when the application has no SPURS instance, or wants the
  mixer on an SPU of its own.  It occupies one SPU for as long as the system is
  open.  `priority` is the SPU thread group priority (16 to 255).
- **SPURS** (`cellMSSystemInitSPURS(memory, config, spurs, priorities)`):
  when the application already runs SPURS and wants the mixer to share its
  SPUs.  The library adds one taskset (with the eight `priorities`, one per
  SPU) and one task to the caller's instance; `cellMSSystemClose` shuts down
  and joins that taskset and leaves the instance to the caller, who finalizes
  it afterwards.  Cost: the task blocks between periods, so the archive carries
  a full task context save area (245 KiB of static data) and a taskset.

Either way the application calls `sys_spu_initialize` once before the
initializer, as for any SPU work.

## Lifecycle

1. `cellMSSystemGetNeededMemorySize(config)` gives the bytes the system needs
   for a `CellMSSystemConfig` (`channelCount` 1..512 streams, `subCount`
   0..31 sub-buses, `dspPageCount` 0..7, `flags`).  Allocate them 128-byte
   aligned; the library lays everything out in that memory and allocates
   nothing else.  An out-of-range configuration stops the program with a
   `MULTISTREAM ASSERT` message instead of returning an error.
2. Open an 8-channel `cellAudio` port and pass its parameters and
   configuration to `cellMSSystemConfigureLibAudio`.
   `cellMSSystemConfigureSysUtil` returns the output's channel count.
3. Call one initializer, then start the port.
4. Once per period, call `cellMSSystemSignalSPU`: it renders one period of
   512 frames (two `cellAudio` blocks) into the next pair of ring blocks
   (blocks 0 and 1, then 2 and 3, and so on, always in that order) and returns
   its address; it waits while that pair is being played, so start the port
   first.  The address points into the port's ring itself: read or change the period at
   once, before that pair is played.  After that it holds silence, and later another
   period.  Without a bound port it renders into an internal buffer and returns that,
   and the next call uses it again.  Call early enough that at least one pair is still
   waiting to be played: a call that starts one block before its pair and is held up
   comes too late, and the port plays silence for that block.  Then call
   `cellMSSystemGenerateCallbacks` on the thread that should run the stream
   callbacks.
5. `cellMSSystemClose` stops the worker and returns the system memory.

`SignalSPU` returns when the period is in the ring: the PPU plans the period
(copying each playing stream's input for the period into a staging area,
advancing its position and raising buffer callbacks), and the SPU decodes,
resamples and mixes it.  While `cellMSSystemGetCallbacksNeeded` holds the
array of streams with a callback, `SignalSPU` waits until `cellMSSystemFreeCallbacksNeeded`.
The hold is a flag that `SignalSPU` looks at before it plans: call
`GetCallbacksNeeded` / `FreeCallbacksNeeded` from the thread that calls
`SignalSPU`, or serialize them with it.  Otherwise the array can change while
you read it.

### Threads

As on the platform, calls may come from any thread at any time, also while
`cellMSSystemSignalSPU` runs in another one, with the few exceptions below.  Call
`cellMSSystemSignalSPU` itself from one thread at a time.  One lock for the whole system does this.
It is free while the SPU works, while a call waits for the audio port and while your
callbacks run, so a callback may use every call, and may wait for another thread.
A setting (volume, routing, equaliser, pitch, pause and so on) that arrives while a period is being mixed
is heard from that period or from the next one on.  So is a Play: a Stop that
has not been carried out yet is taken back, and no FINISHSTREAM comes.  Close and new buffers act at once.

You may free a buffer after `cellMSStreamClose`, or after `cellMSStreamSetFirstRead` or `cellMSStreamSetSecondRead`
has replaced it, when no slot of any stream still names it.  Play keeps both buffers.  A callback that is still
waiting may carry the address of a buffer that you have freed.

- The start-up calls (`cellMSSystemInit...`, `cellMSSystemConfigureLibAudio`, `cellMSSystemConfigureSysUtil`,
  `cellMSSulphaInit`, `cellMSSulphaShutdown`) and `cellMSSystemClose` must not run beside any other call.  A port
  that is replaced must stay open until `cellMSSystemSignalSPU` has returned.
- `cellMSDSPResetPage` waits while the SPU works, because the SPU may be loading an effect from that page.
- `cellMSSystemGetCallbacksNeeded` belongs to the thread that calls `cellMSSystemSignalSPU` (see above).
- `cellMSCoreGetVolume8`, `cellMSCoreGetVolume64`, `cellMSCoreGetEQ`, `cellMSCoreGetDSPParamAddr` and
  `cellMSCoreGetMasks` return an address inside the system.  What you read or write through it is
  outside the lock.
- `cellMSFXDelayInit`, `cellMSFXFdnInit`, `cellMSFXI3DL2Init`, `cellMSFXReverbInit` and the four
  `SetParams` calls of the same effects are not safe from two threads at once on the platform either.

### When a call comes late

The port plays a block every 5.33 ms.  A call that begins N blocks before its pair has at most N times
that until the first of the two is due.  A pair that is late leaves silence for the rest of the round
through the ring, and then the sound goes on in order.  In our runs in RPCS3, with a ring of 8 blocks,
such a hole lasted about 37 ms.  The time was lost waking the worker or between two calls of the
program, not in the mixing.  Call as early as the ring allows; four blocks ahead is a good aim, but no
guarantee.  A PS3 may read a block earlier than RPCS3 does.

Lateness adds up: six blocks, about 32 ms, are written ahead, and a program whose calls are late by
more than that in sum plays a short silence (seen in RPCS3).

If the worker cannot be woken (a failed mailbox write or SPURS signal),
`SignalSPU` returns `NULL` and `cellMSSystemGetLastError` reports
`CELL_MS_ERROR_RESOURCEUNAVAIL`; that period is not played.  The streams planned
for it have already advanced and their callbacks are raised.

A call that succeeds clears the last error, as on the platform, so read
`cellMSSystemGetLastError` right after the call that failed.  That holds across
threads too: a `SignalSPU` on its own thread also clears it.  When they succeed,
`cellMSCoreGetVolume1`, `cellMSStreamSetPriorityBankMaxLimit`, `cellMSFXEQInit`
and the `cellMSSulpha*` calls leave it as it was.

## Streams

`cellMSStreamOpen` returns the lowest free stream number.  Set its format with
`cellMSStreamSetInfo` (input type 16-bit PCM big- or little-endian, or 32-bit
float, with 1 to 8 channels, or [VAG](#vag-streams) with 1 or 2; a pitch in Hz), give it a buffer with
`cellMSStreamSetFirstRead` and, for gapless playback, the next one with
`cellMSStreamSetSecondRead`, then `cellMSStreamPlay`.
`cellMSStreamSetInfo` works once for each opened stream: a second call fails with
`CELL_MS_ERROR_BADMODE`.

- **Status:** after `Play` the stream reads `CELL_MS_STREAM_ON |
  CELL_MS_STREAM_PENDING` (17) until the first period mixes it, then
  `CELL_MS_STREAM_ON` (1); after a stop it reads `CELL_MS_STREAM_OFF`.
  A paused stream keeps its position.
- **Callbacks:** the two buffers take turns.  When one is used up the stream goes
  on with the other and raises `CELL_MS_CALLBACK_MOREDATA` with the finished
  buffer and its size; the finished one is queued again, so a program can refill
  it in place, or set another with `cellMSStreamSetSecondRead`.  Without a
  second buffer (`SetSecondRead(s, 0, 0)`) the stream ends with the playing one:
  it raises `CELL_MS_CALLBACK_FINISHSTREAM` and is off, or, opened with
  `CELL_MS_STREAM_AUTOCLOSE`, raises `CELL_MS_CALLBACK_CLOSESTREAM` and closes.
  `cellMSCoreStop` ends a stream the same way.  Both callbacks carry the buffer
  that was queued and its size (0 without one).  `cellMSStreamPlay` after the
  end or after a stop starts the same buffer again.  Callbacks run from
  `cellMSSystemGenerateCallbacks`, never from `SignalSPU`.  A stream has one
  pending callback, the newest: call `GenerateCallbacks` after every period, or
  a `MOREDATA` can be replaced by the next one (the end of a stream is never
  lost).  With buffers shorter than a period (512 output frames) several can end
  in one period; the callback names the last one.  Opening the number again drops
  what was pending.
- **Pitch:** a stream reads `pitch / 48000` input frames per output frame;
  the position below one frame carries from period to period (a 44.1 kHz
  stream reads 470 frames, then 940 in total, then 1411).  The step is rounded down to 1/65536 frame
  and is the same in every period.  In RPCS3 the platform's library falls about 2 frames in 100000
  behind that at some pitches (36000, 192000); this is not copied, and not checked on a PS3.

### `Play` and `SetFirstRead` while a stream plays

Both calls take effect in the next period, in which the old sound crosses over into the new one:

- **`cellMSStreamPlay`** starts the buffer that is playing again, the first or the second one.
- **`cellMSStreamSetFirstRead`** puts the new buffer in the place of the one that is playing and goes
  on **at the same byte**, not at its beginning.  To hear it from the beginning call
  `cellMSStreamPlay` after it.
- **A new buffer that ends before that byte** is over at once: the stream raises
  `CELL_MS_CALLBACK_MOREDATA` for it and goes on with the second buffer.  Without a second one the old
  sound fades out and the stream ends.

The old buffer is yours again when `cellMSStreamSetFirstRead` returns: the library has copied what it
still needs.  It has room for 31 such sounds of one channel with 16 bits at 48000 Hz in one period, or
fewer that are longer; when there is no room, the old sound is cut off and only the new one fades in.
Until the period has come, further calls keep the first old sound and the last new buffer.

**`initialOffset`** of `CellMSInfo` is a delay, not a place in the buffer: after each
`cellMSStreamPlay` the sound comes that many output samples late (0 to 511; at 48000 Hz, whatever
the pitch), and the position stays at the start of the buffer until then.  At another pitch than 48000
the curve that leads up to the first sample can begin one or two input samples before it.  It is for
starting several streams a few samples apart.  A PCM stream with another value ends in its first
period, silent, with the callback of a normal end (`CELL_MS_CALLBACK_FINISHSTREAM`, or
`CELL_MS_CALLBACK_CLOSESTREAM` with `CELL_MS_STREAM_AUTOCLOSE`).  To start inside a buffer, pass a
later address and a smaller size.

`cellMSStreamPlay` also ends a pause: the stream sounds from the beginning of its buffer in the next
period.  It starts the [envelope](#envelopes) from its beginning and ends a release.  And it takes back
a `cellMSCoreStop` with `CELL_MS_STOP` that no period has carried out yet.

These rules were measured on the platform's library in RPCS3, not yet on a PS3.  Four differences, also
measured in RPCS3 and not on a PS3:

- After `Play` on a paused stream the status reads `CELL_MS_STREAM_ON` here; on the platform it keeps
  the pause bit although the stream sounds.
- `Play` after a stop that has been carried out starts the stream again here; on the platform the stream
  ends at once, with a second `CELL_MS_CALLBACK_FINISHSTREAM` and without a sound.
- `Play` alone starts the envelope again here.  On the platform call `cellMSEnvSetup` before that
  `Play`: without it the sound drops to almost nothing and rises again only very slowly.
- The delay of `initialOffset` is exact here, also with two channels and for VAG; on the platform it is
  up to one sample off, two channels go on in the middle of a frame, and VAG plays noise.

### VAG streams

A stream with the input type `CELL_MS_ADPCM` plays the 16-byte blocks of a VAG file (28 samples
each, about 3.5 times smaller than 16-bit PCM).  The SPU decodes them.  Pitch, volumes, fades,
envelopes, the equaliser, loaded effects and the callbacks work as for PCM.

- **Use it for** many or long sounds, where memory counts.  **Use PCM** when the samples must
  stay exactly as they are, because VAG loses quality.
- **Skip the header.**  A VAG file begins with 48 bytes that are no sound.  Give the stream the
  address behind them and the size without them; otherwise they play as a short noise.
- **Loops** are made with the buffers, not with the flags in the blocks, which do nothing here (as
  on the platform).  Give the same buffer as the second one too, and it repeats without a gap:
  `cellMSStreamSetSecondRead(s, data, size)`.
- **Two channels** are one block for the left and one for the right in turn.  `cellMSStreamSetInfo`
  refuses more than two with `CELL_MS_ERROR_INVAL`.
- **Pitch** works up to 96000.  From there to 192000 the stream moves as at 96000.
- **A loop that starts later in the sound:** give that part as the second buffer, and again in each
  `CELL_MS_CALLBACK_MOREDATA`.  Otherwise the whole sound follows the first loop, because the buffers
  take turns.  Sample: `samples/audio/hello-mstream-vag`.
- **Position:** `cellMSStreamGetCurrentPlayPos` gives the start of the block that is playing (of the
  pair of blocks with two channels).
- **`initialOffset`** is the [delay](#play-and-setfirstread-while-a-stream-plays) that PCM has.  A value
  outside 0 to 511 is refused with `CELL_MS_ERROR_INVAL`.
- **Each block needs the samples before it.**  They are kept from one buffer to the next and over a
  pause.  A stream that starts begins without them.
- **[`Play` and `SetFirstRead` while it plays](#play-and-setfirstread-while-a-stream-plays)** move by
  whole blocks: the place inside the block stays, and the first block follows the samples that came
  before the block that was playing.  So a new sound begins up to 27 samples in, and not quite clean.
  For a clean start stop the stream first, or play the new sound on a stream of its own.
- **Size:** if the last block is cut off, the samples that are there play.  Nothing behind the given size
  is read.  A buffer below 16 bytes has no sound.

The samples are not always those of `vagconv decode`, which rounds to whole numbers after each
step.  This library follows the platform, which keeps fractions.  In a test with noise, 1903 of 3080 samples
differed, by 1.4 of 32768 steps on average and 15 at most; very loud sounds that reach the limits can
differ by thousands of steps.

## Core: volumes, pause, routing, masks

- `cellMSCoreSetVolume1`, `SetVolume8` and `SetVolume64` set one gain, one
  input channel's eight speaker gains, or the whole 8 x 8 matrix.
- `cellMSCoreSetPause` and `cellMSSystemSetPause` pause one stream or the
  whole system (its position holds).  `cellMSCoreSetBypass` removes a
  stream's dry path: the stream keeps playing (position, callbacks, status)
  without a dry contribution.
- **Routing:** the first argument of `cellMSCoreSetRouting` is a bus number
  (`CELL_MS_MASTER_BUS` or a sub-bus).  Every sub-bus feeds the master at 1.0
  by default.  A route that would form a cycle, route a bus to itself or route
  from the master returns `CELL_MS_ERROR_CIRCULARDEPEND`;
  `cellMSCoreSetRouting8` returns `CELL_MS_ERROR_BADMODE`.
- **Masks** belong to buses (the master included): on a stream,
  `cellMSCoreSetMask(s)` sets `CELL_MS_ERROR_INVALID_TYPE`.

## Per-stream bus routing

A stream feeds the bus named in its `SubBusGroup` at gain 1.  What else it may
feed depends on the system flags:

- **With `CELL_MS_ROUTABLE_STREAMS_FLAG`** a stream may feed several buses, each
  with its own dry and wet gain: `cellMSStreamSetRouting(s, bus, g)` sets both
  to `g`, `SetRoutingDry` and `SetRoutingWet` one each.  `GetRouting` reads the
  dry gain, `GetRoutingWetDry` both, and `GetRoutingMask` has bit `n` set while
  the dry or the wet gain to bus `n` is not 0 (bit 0 = master).
  `cellMSStreamClearRouting(s, CELL_MS_WET)` zeroes every wet gain;
  `CELL_MS_DRY` zeroes every dry gain, the one to the stream's own bus
  included; `CELL_MS_WET_AND_DRY` does both.  `SetSub` is refused.  A bus
  works on samples when its bit is set in `cellMSCoreRoutingInit`, on
  frequencies otherwise; a stream can only feed buses of the kind it was set up
  with (`CELL_MS_ERROR_BUSMISMATCH`), and equalisers act on frequency buses only.
- **Without the flag** a stream feeds exactly one bus: `cellMSStreamSetSub(s,
  bus)` moves it there at gain 1, again only to a bus of the same kind.  `SetRouting`, `SetRoutingDry` and
  `SetRoutingWet` are refused and `ClearRouting` does nothing.

Refused calls return -1 with `CELL_MS_ERROR_BADMODE` from
`cellMSSystemGetLastError`.  The 8-channel forms (`SetRouting8`, `Dry8`,
`Wet8`) are refused in both modes for now.  An invalid stream, or a bus number
without `CELL_MS_BUS_FLAG` or beyond the configured sub-buses, is refused with
`CELL_MS_ERROR_INVAL` and the call does nothing.  Gains are stored as given,
without a range check.

## Dry and wet

A stream, a sub-bus and the master each send their sound out two ways, and the
two are added.  Dry: the dry volumes, times the dry route.  Wet: the wet input
gain (`cellMSCoreSetWetInGain`, 1 by default), then the wet volumes, times the
wet route.  All volumes start at 0, so a path is silent until it gets one.  The
wet path of a stream is mono: its channels, each with its own gain
(`cellMSStreamSetWetInGains`), are added, and only the wet volumes of channel 0
count.  `cellMSCoreSetBypass` closes either way of a stream, and an equaliser
can be used on either way.

## Bus volumes and the mix

Every bus, the master included, has its own 8 x 8 volume matrix, set with
`cellMSCoreSetVolume1`, `SetVolume8` or `SetVolume64` by passing the bus
(`CELL_MS_MASTER_BUS`, or `CELL_MS_BUS_FLAG | n`) where a stream number would
go.  **A bus volume starts at 0, so nothing is heard until the application sets
the master bus volume** (for example unity on each speaker with `SetVolume64`).

A stream reaches the output through each bus it routes to, and the gains
multiply along the way: the stream's volume matrix, its route gain to the bus,
the bus's volume matrix, the bus-to-bus route volume (`cellMSCoreSetRouting`)
and finally the master volume.  Sub-buses start routed to the master at 1.0, so
a sub-bus that also routes through another sub-bus reaches the master by both
paths.  A bus with volume 0 passes nothing.

## Envelopes

`cellMSEnvSetup(stream, &env)` gives a stream a volume envelope of up to 33
points: `X` in milliseconds from the start of play (strictly increasing), `Y`
the gain.  Between points the gain moves linearly (`CELL_MS_ENVELOPE_LIN`), or
with the progress squared (`CELL_MS_ENVELOPE_EXP`).  Before the first point the
gain is the first `Y`; after the last it holds the last `Y`, or, with
`LoopStart` set to a point index, time returns to that point and the envelope
repeats from there.  The envelope is evaluated once per 128 output frames.
On a stream that is playing, whatever changes its gain crosses over in the next
period: the old envelope goes on and falls while the new one rises from its
beginning.  That holds for `cellMSEnvSetup`, for `KEYOFF` and for the bypass; a
pause or a stop in the same gap lets the old envelope fade out.
The platform keeps the new envelope silent for its first 128 frames, also at a
start, which makes a step; here it is heard from the first frame, up to 2.7 ms
earlier (measured in RPCS3, not on a PS3).
`cellMSStreamPlay` on a stream that has ended or was stopped plays the envelope again as the first time.
On the platform it does so only after `cellMSEnvSetup`; without it the stream stays nearly silent or
ends at once.  Call `cellMSEnvSetup` before each such `Play` to restart the envelope on both.

`cellMSStreamSetEnvBypass(stream, CELL_MS_BYPASSED)` stops the envelope
changing the sound while it keeps advancing; `cellMSStreamGetCurrentEnv` reads
the last value used (1 without an envelope; 0 after a stop or the
end of a release, while the last value stays when the data runs out and after
a stop that is carried out in a pause).  A closed stream still reads its value, 0 when it was
never opened, and that is no error.  Setup is refused with
`CELL_MS_ERROR_INVALIDENV` for no points or more than 33, `X` not increasing, a
`LoopStart` past the last point or an unknown `Type`.  `Y` is not
range-checked.

`cellMSCoreStop(stream, CELL_MS_KEYOFF)` on a stream whose envelope has a
`ReleaseRate` starts the release: the envelope goes on, multiplied by a factor that falls from 1 to 0
in `ReleaseRate` milliseconds, and then the stream stops (with its
`CELL_MS_CALLBACK_FINISHSTREAM`).  So a note fades out in the same time whatever its level is.
`cellMSEnvSetup` during a release starts both again, with the new `ReleaseRate`; when that is 0
the stream fades out in the next period and ends.  While the envelope is bypassed there is no release
to hear: `KEYOFF` then, or the bypass during a release, ends the stream like `CELL_MS_STOP`.  Without a release,
`KEYOFF` stops the stream like `CELL_MS_STOP`.

Every stream fades in over its first 512 frames after `cellMSStreamPlay` and
after a pause ends (a raised cosine from 0.04 to 0.96), which avoids a click.
Changes of volume cross over in the same way.  The exception is what plays into a bus with an effect
that works on samples: such an effect gets the sound without these fades, at a start, a pause, a stop
and a change of volume, so an echo repeats the hard edge.  Let the sound itself begin and end softly
there.  The platform does the same (measured in RPCS3, not on a PS3).
Pausing a stream sounds one more period fading out, with its position held;
`cellMSCoreStop` with `CELL_MS_STOP` sounds one more period fading out and
advancing, then raises `CELL_MS_CALLBACK_FINISHSTREAM` and reads OFF.
The [effects](#effects) of a stream that is stopped are called once more, with silence, and what they
make then is heard in full; it fades out in the period after, when the stream already reads OFF.

## Priority banks

Each stream has a priority level and one of 32 banks
(`cellMSStreamSetPriorityLevel`, `SetPriorityBank`); each bank has a stream
limit and a threshold (`SetPriorityBankMaxLimit`, `SetPriorityBankThreshold`).
A lower level is more important.  Streams start at `CELL_MS_PRIORITY_OFF` in
bank 0, which keeps them out of the ranking (they always play and never count
toward a limit); banks start unlimited (`CELL_MS_PRIORITY_UNLIMITED`, 512) with
the threshold at `CELL_MS_PRIORITY_MAX_THRESHOLD`.

Every period, a bank whose playing ranked streams number no more than its
limit plays them all.  Over the limit, only streams whose level is at or below
the threshold may play, and only the `limit` most important of them (a tie
goes to the lower stream number); the rest are muted.  A muted stream reports
`CELL_MS_STREAM_PRIORITY_MUTE` in its status, is silent, and keeps advancing
and asking for data, so it comes back in place when it is unmuted.  Paused
streams keep their place in the ranking.  A bank above 31, a limit outside
0..512 or a threshold outside 0..10000000 is refused with `CELL_MS_ERROR_INVAL`.

## Sulpha

Sulpha is a PC program that shows the streams, buses and effects of a running
title. This library has no link to it. The 13 `cellMSSulpha*` calls exist so that
a title that starts Sulpha builds and runs:

- `cellMSSulphaInit` needs at least 1 MB (`CELL_MS_ERROR_OUTOFRANGE` below that)
  and uses the memory until `cellMSSulphaShutdown`.
- `cellMSSulphaDECI3Start` returns 0, and `cellMSSulphaGetStatus` stays at
  `CELL_MS_SULPHA_ENABLED_INACTIVE`: no PC connects.
- `cellMSSulphaFileConnect` fails with `CELL_MS_ERROR_RESOURCEUNAVAIL`; nothing is
  recorded.
- Names get the lowest free ID. Naming the same object again returns its ID; a
  static sample gets a new ID each time. When all IDs are taken the call fails with
  `CELL_MS_ERROR_NOFREESTREAMS`. The text of names and comments is not kept.
- Up to 1024 shapes exist at a time; this limit is the choice of this library, not a
  measured one.

## Changes cross over

Every change to the sound takes one period (10.7 ms) and does not click: play, stop,
pause and resume, the dry bypass, a priority mute, the equaliser switch, and any
volume or route between the stream and the output.  The sound as it was falls with
`0.5 + 0.46 cos` while the sound as it is rises with the mirrored curve; both were
measured.  During that period a changed stream is mixed twice.  One difference from
the platform: `cellMSStreamClose` ends a stream without equaliser at once, because its
buffers belong to the caller again; stop it first and close it when it reads OFF.

## Equaliser

`cellMSCoreSetEQ(chNo, values)` gives a stream or a bus (`CELL_MS_SUBBUS_n`,
`CELL_MS_MASTER_BUS`) 512 factors, one for each band of
46.875 Hz from 0 to 24000 Hz; 1.0 leaves a band unchanged.  The library keeps the
pointer: the array must be 16-byte aligned (`CELL_MS_ERROR_INVAL` otherwise) and stay
valid, and a change to it is heard from the next period.
`cellMSCoreSetEQEnable(chNo, CELL_MS_DRY, CELL_MS_EQENABLED)` switches it on.  It
works on overlapping blocks of 1024 samples without delay: the mixer reads 512
samples ahead, so queue the next buffer before the last 512 samples of the current
one.  Switching on and off crosses over within one period.  A stream whose equaliser
is off does not go through the filter at all.

The `cellMSEQ*` calls calculate the 512 factors from a curve: points with a frequency
in Hz and a gain **in percent** (100 is unchanged), joined by lines, half cosines or
cubes.  `cellMSEQGet512Points` and `cellMSEQInitMorphEQ` write only the bands between
the first and the last point and leave the others as they were, so start with a
point at 0 Hz and end with one at 24000 Hz, or fill the array first.  `cellMSEQSetTag` moves all points of one tag, and `cellMSEQInitMorphEQ` with
`cellMSEQGet512PointsMorphed` mixes two curves.

When to use it: to shape single sounds (muffle a voice behind a door, remove rumble).
Each input channel of an equalised stream costs an additional transform on the SPU,
so leave it off where it is not heard.

On a bus it shapes everything that plays through the bus.  The factors of a stream, of
every bus on its way and of master multiply (measured), and they are applied in one
transform.  A bus equaliser therefore costs a transform for each input channel of each
stream that plays through it, and one more when a stream reaches the output by ways
with different equalisers.  Streams on other buses cost nothing.  For one or two
sounds, set the stream's own.  At most 64 combinations of a bus and the set of
equalisers behind it are kept apart, one for every bus included; further sets of a bus
are played through the equalisers of its first one.

## Effects

An effect is a small SPU program that works on blocks of sound.  A stream and a
bus have eight slots each, used in order.

1. Ask for effect pages in the configuration (`dspPageCount`, up to 7; one page
   holds 12 KiB of effects).  Only then does the library start the larger worker
   that can run effects; without pages nothing changes.
2. Load the program with `cellMSDSPLoadDSPFromMemory`.  Its handle can be used in
   any number of slots.  `cellMSDSPResetPage` empties a page.
3. Put it in a slot with `cellMSCoreSetDSP`, fill in its parameters through
   `cellMSCoreGetDSPParamAddr`, and turn it on with `cellMSCoreBypassDSP(...,
   CELL_MS_NOTBYPASSED)`.  `cellMSCoreSetDSP` always turns the slot off, also
   when it sets the same effect again.

- A stream's effects work on its wet path, one channel; give the stream a wet
  volume with `cellMSCoreSetVolume1(s, CELL_MS_WET, ...)`.  They run in every
  period in which the stream plays, also when nothing of it is heard.  After
  `cellMSCoreStop` they get one more block, of silence.
- A bus's effects work on its wet path, 8 channels: everything that plays into
  the bus.  Give the bus a wet volume (`cellMSCoreSetVolume64(bus, CELL_MS_WET,
  ...)`), and no dry one to hear the changed sound alone.  They
  run in every period.  `cellMSCoreSetMask` says which channels each of the
  effect's 8 calls adds up and which ones get the result.
- An effect works on frequencies or on samples.  `cellMSCoreRoutingInit` names the
  buses that work on samples; a stream works like the bus it plays into.  An
  effect of the other kind is passed over.
- A stream opened with `CELL_MS_STREAM_AUTOCLOSE` stays open after its data while
  one of its effects asks for more (an echo).  It raises
  `CELL_MS_CALLBACK_FINISHEDDRY` at the end of the data and
  `CELL_MS_CALLBACK_CLOSESTREAM` when the effects are done.
- An equaliser of the stream or bus comes before its effects.
- When a period fails (`SignalSPU` returns `NULL`), effects that have run are not
  run again for it, and the others get the same `state` in the next period.

To write an effect, include `<cell/mstream_effect.h>` in an SPU program; the
header has the link command and the rules.  Use effects for echoes, filters and
delays.  For a plain tone control the equaliser costs less.

**Stack:** the functions of an effect, with everything they call, have about 15 KiB of stack in
the SPURS worker and 25 KiB in the SPU thread.  Stay well below 15 KiB.  Put large buffers into
the work memory that each call gets (`CELL_MS_EFFECT_WORK_BYTES`, 40960 bytes), never into local
arrays: four local arrays of 1024 floats are already too much.  Nothing checks this while the
program runs.

**DMA:** an effect that keeps data in main memory uses tag 2 (`CELL_MS_EFFECT_DMA_TAG`) and waits
for all its transfers before it returns.  Tag 1 is the library's.

**Cost:** each chain of effects takes two transforms per channel when it works on
frequencies, plus the effects themselves.  Up to 16 streams with effects are
rendered in one batch; more take further batches.

### Ready-made effects

Thirteen effects come with the library.  Each is in
`$PS3DK/ppu/lib/pic/multistream` as an object to link, `mstream_dsp_<name>.ppu.o`
(with the symbols `_binary_mstream_dsp_<name>_pic_start`, `_end` and `_size`), and
as a file to load, `mstream_dsp_<name>.pic`.  LP64 programs link the objects from
`ppu/lib/lp64/pic/multistream`.

| Name | Set up with | What it does |
|---|---|---|
| `distortion` | `cellMSFXDistortionInit` | a curve of the level with a gate and a limit, mixed with the dry sound |
| `softclip` | `cellMSFXSoftClipInit` | rounds the peaks off |
| `ringmod` | `cellMSFXRingModInit` | the sound times a sine |
| `filter` | `cellMSFXFilterInit` | one of 12 filters for each channel |
| `para_eq` | `cellMSFXParaEQInit` | four such filters in a row for each channel, or a steep low-pass for a bass speaker |
| `eq` | `cellMSFXEQInit` | a gain for each of the 512 bands |
| `meter` | `cellMSFXMeterInit` | measures the peak and the RMS level, the sound passes unchanged |
| `delay` | `cellMSFXDelayInit` | four echoes of up to 1 s, each with a filter and feedback |
| `reverb` | `cellMSFXReverbInit` | a room: seven early reflections, then a dense tail of 0.75 to 12.7 s |
| `compressor` | `cellMSFXCompressorInitCalc`, `InitApply` | turns a range of bands down while they are loud |
| `multi_compressor` | `cellMSFXMultiCompressorInitCalc`, `InitApply` | the same for the channels of a bus, each with its own settings and gain |
| `multi_compressor_TD` | the same calls | the same on samples, without a range of bands |
| `aux_send` | `cellMSFXAuxSendInit`, `Set`, `SetVolumes` | passes the sound and sends a part of it to auxiliary returns |
| `aux_return` | `cellMSFXAuxReturnInit`, `SetThruMix` | adds what was sent to the sound of its bus |

- All but `compressor`, `multi_compressor` and `eq` work on samples: name the bus in `cellMSCoreRoutingInit`.
- The compressor works on frequencies and takes two slots with one record
  (`CellMSFXCompressorInfo`, 16-byte aligned): the first measures (`InitCalc`), the
  second changes the sound (`InitApply`).  Put them on different streams or buses
  to let one sound turn down another.  `ratio` is the rise that is left of 1 dB above
  `threshold`: 0.25 is the usual "4 to 1".  On a bus all calls share the record, so
  `attack` and `release` pass once for each call.
- The two `multi_compressor` effects take two slots as well, with an array of one record for each
  channel.  After `InitApply`, tell each channel what it listens to with
  `cellMSFXMultiCompressorApplyAddInput(params, channel, measured channel)`; until then only
  `makeupGain` works.  For a stereo bus whose sides must keep their balance, add both measured
  channels to both sides and set `CELL_MSFX_COMPRESSOR_CHAN_VOLUMES_MAX` in `flags` of both
  records.  `multi_compressor_TD` measures the RMS level of the samples, or the highest
  sample with `CELL_MSFX_COMPRESSOR_PEAK_MODE`; a full level of 1.0 is 0 dB there.
  `InitApply` does not touch `CompressorCur`: if it is 0, the sound fades in with `release`.
- `aux_send` and `aux_return` let many sounds share one effect, such as a delay: put `aux_return`
  into a slot of a bus and the shared effect into the next slot, and `aux_send` on the streams or
  buses that use it.  Sends to the same channel of a return add up.  A send keeps adding while
  its return does not run, so turn the sends off (volume 0) before you take the return away.
  Both memories must be 16-byte aligned and stay valid while the effects play.
- Call `Init` with the slot's parameters (`cellMSCoreGetDSPParamAddr`) while the
  slot is off, then turn it on.  The `Set` calls may change it while it plays, for
  one channel or, with -1, for all (the parametric equaliser takes no -1).  A stream's effect uses channel 0.
- The filter, the parametric equaliser, the delay and the reverb need memory from the application,
  16-byte aligned, of the size `GetNeededMemorySize` gives (384 bytes; 384 bytes for each
  two channels; 192,960 bytes for each channel; 108,160 bytes for each channel).
  It must stay until the slot is empty and a period has passed.
- `cellMSFXParaEQSetLFE` replaces the four filters of a channel by a low-pass with a fixed
  corner.  The one with six poles is flat and falls 4 dB at 120 Hz and 31 dB at 200 Hz; the
  one with eight is level to 0.1 dB up to 120 Hz and falls 45 dB at 160 Hz.
- The gains of `eq` (512 floats, 16-byte aligned) belong to the application and are read for
  every block.  `cellMSEQGet512Points` can write them from a curve.
- `meter` writes one `CellMSFXMeter` for each channel (16-byte aligned) every 512 samples.
  The largest values stay until the application sets them back to 0.
- A delay time is rounded down to a multiple of 4 samples.  Every one of the four
  needs a time of at least 5.4 ms, also one whose volume is 0.
- The reverb is this library's own design.  Its level, decay and swelling follow measurements of the
  established one to about 1 dB with the usual settings and to about 3 dB with full damping or
  diffusion; the single echoes are others.  `fDryVolume` 0 is right behind an `aux_return`.
- The delay and the reverb always ask to go on, so a stream with one of them that was opened
  with `CELL_MS_STREAM_AUTOCLOSE` stays open after its data.  Take the effect out of the
  slot when the echoes have faded.
- The loudness of a distortion jumps at the limit in the lower half of the wave: a
  level that reaches `fLimit` there gives silence.

Differences from the platform's effects: a channel that does not exist is refused
or left alone where theirs writes outside the memory, delays under 10.7 ms are exact, the
first two bands of each 16 in `eq` get their own gain and not that of another band, and a
resonance of 0 or less is taken as a very small one.

A filter close to 0 Hz or to 24000 Hz (about 11 Hz for the kinds with two poles
and an ordinary resonance), or with an almost endless resonance, becomes the
plain gain that it tends to, so that a change while it plays cannot leave a sound
that rings on or grows.  The gain of a filter is limited to 200 dB up or down.

Samples: `samples/audio/hello-mstream-ready-effects`, and for the equalisers, the meter,
the `multi_compressor` effects, the send and return and the reverb
`samples/audio/hello-mstream-bus-effects`.

## What is not rendered yet

Each playing stream is rendered through its whole dry path (stream volume,
routes, bus volumes, master volume).  A stream playing at another rate is
interpolated linearly up to half the output rate (`pitch` <= 24000) and with a
Catmull-Rom cubic above it, as the platform does.  The
following are accepted, validated and stored, but not yet part of the sound;
they arrive with later batches:

- compressed input: ATRAC3 and MP3.  `cellMSStreamSetInfo` returns success and the stream reads as
  playing, but it is silent and its position does not move.  Decode such a sound to PCM first.

## Limits and costs

- Up to 64 streams are rendered per SPU batch from a 132 KiB staging area; a
  period with more streams, or with more input than fits, takes several
  batches.  One 8-channel float stream at four times the output rate needs
  about 64 KiB of staging, or 130 KiB with the equaliser, so any single stream
  fits.  A stream needing more than that for one period cannot occur: above four times the output rate
  (`pitch` over 192000) a stream holds its position and is not mixed.
- The SPU worker uses about 215 KiB of local store (staging, voices, the
  period and the equaliser); the SPURS task fits the task area with room for its stack.
- Time of the SPU for one period of 10.67 ms, measured on a PS3 (median of the periods of one run):

  | Streams | Worker | Steady volumes | Changing volumes |
  |---|---|---|---|
  | 16 mono, 16-bit | plain | 0.70 ms | 0.82 ms |
  | 16 mono, 16-bit | with effects | 0.71 ms | 1.31 ms |
  | 8 stereo, 16-bit | plain | 0.52 ms | 0.66 ms |
  | 8 stereo, 16-bit | with effects | 0.54 ms | 1.05 ms |
  | 30 mono, VAG | plain | 1.96 ms | 2.20 ms |
  | 30 mono, VAG | with effects | 1.97 ms | 3.10 ms |

  The sounds were recorded at 44100 Hz, one SPU rendered, the streams went straight to two
  speakers and no effect ran.  "Changing" means that every stream gets a new volume in every
  period, so each is mixed as it was and as it is ([Changes cross over](#changes-cross-over));
  a mono or stereo stream without equaliser that goes to the output is read once for both.
  A bus, an equaliser or an effect costs more.
- `SignalSPU` waits for the SPU each period.  Overlapping the render with the
  caller is planned once console timing shows it pays.

## Sample and tests

- `samples/audio/hello-mstream-1` plays two tones, a chord, a pause, an
  equaliser and a fade through three streams and checks positions, refills, status
  and the loudest sample of the mix; build it
  with `-DMSTREAM_SPURS=ON` to use the SPURS initializer instead of the SPU
  thread.  It prints `MSTREAM1_OK`.
- `tests/sdk/libmstream-core-test.sh` builds the core and the mixer with the
  host compiler (sizing, stream table, callbacks, routing, the mixer's batching
  and sub-frame position, and the SPU job record's layout);
  `tests/sdk/libmstream-core-mutants.sh` proves each named check catches a
  broken line.
- `tests/sdk/libmstream-adpcm-test.sh` checks the VAG decoder against the measured rule in exact
  arithmetic, the SPU's half against the PPU's, and whole streams against the same sound as PCM,
  also through both SPU workers with transfers that happen as late as they may.
- `tests/sdk/libmstream-eq-test.sh` (curves) and `tests/sdk/libmstream-eqmix-test.sh`
  (the filter and equalised streams) compare with measured values, with controls.
