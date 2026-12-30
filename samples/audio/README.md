# audio/

cellAudio mixer + cellAudioOut configuration / discovery.

[`hello-ppu-mic`](hello-ppu-mic/README.md) captures bounded raw PCM
with per-channel integer peak/RMS meters and ordered cleanup in both ABIs.
Its default requires an Eye and exactly four channels at 48 kHz; generic USB
capture is explicit. Eye array capture remains pending hardware validation.

`hello-ppu-audio-multistream` uses three real stereo `cellAudio` ports for
independent tones, per-port gain phases and a shader-free gain display.
Its finite-run log checks submission and port progress; audible output is
validated separately. See its README for the `libmixer` placeholder limit.

| Sample | Validates | Status |
|---|---|---|
| [`hello-ppu-mic`](hello-ppu-mic/README.md) | captures bounded raw PCM with per-channel integer peak/RMS meters and ordered cleanup in both ABIs |  |
| `hello-ppu-audio-multistream` | three stereo `cellAudio` ports for independent tones, per-port gain phases and a shader-free gain display |  |
| `hello-ppu-audio` | cellAudio Init / PortOpen / PortStart / Stop / NotifyEventQueue / AddData chain; plays a chip-tune melody via direct ring fills against `libaudio_stub.a` | **green** + RPCS3 runtime-verified |
| `hello-ppu-audio-out` | cellAudioOut surface in `<cell/cell_audio_out.h>`: GetNumberOfDevice / GetDeviceInfo / GetState / GetConfiguration via `libsysutil_audio_out_stub.a`, then a 1 s 440 Hz sine tone through cellAudio so both the discovery API and the mixer downstream get exercised in the same boot | **green** + RPCS3 runtime-verified (nDevice=0 is an RPCS3 HLE quirk; FNIDs resolve and tone plays) |
| `hello-ppu-audio-out-devices` | read-only list of the audio output devices: the primary output through `cellAudioOutGetDeviceInfo`, then every device through the multi-device queries `cellAudioOutGetAvailableDeviceInfo` / `cellAudioOutGetDeviceInfo2` (module `avconf_ext`); changes no setting; then plays a short two-note chime through a cellAudio port; ends `AOUTDEV EXIT clean` | RPCS3 run clean |
| [`hello-ppu-vag`](hello-ppu-vag/README.md) | VAG files made by `vagconv build` (`ps3_add_vag`), decoded on the PPU, compared with `vagconv decode` and played through `cellAudio`: once to the end, then round its loop; ends `VAG_OK compared=N` | RPCS3 (ILP32 and LP64) |
| [`hello-spu-vag`](hello-spu-vag/README.md) | up to 64 VAG voices, each with its own pitch, gains and loop, decoded and mixed by one SPU thread; compares with `vagconv decode` and with the PPU, prints the time for 1, 16 and 64 voices, then plays; ends `SPUVAG_OK compared=N scene=M` | RPCS3 (ILP32 and LP64) |
| `hello-ppu-voice` | `cellVoice` PCM loopback: an `IN_PCMAUDIO` port connected to an `OUT_PCMAUDIO` port; a short phrase goes in, the engine output comes back and plays through a cellAudio port; ends `VOICE EXIT clean` |  |
| `hello-snd3-1` | `libsnd3.a` Batch 1 foundation internals (HD3 parser, pitch/velocity utilities, double-buffered request queue, 2ch/4ch VAG ADPCM + noise + ADSR + delay software synthesizer; then plays a short melody through an audio port); prints `SND3_1_OK` |  |
| `hello-snd3-2` | `libsnd3.a` Batch 2 voice-management internals (reservation, priority stealing, group mutual exclusion, sustain hold, pitch bend, pan/panEx, voice lookups, refresh; then plays a short melody through an audio port); prints `SND3_2_OK` |  |
| `hello-snd3-3` | `libsnd3.a` Batch 3 core API (init/exit, caller request queue, 2ch/4ch output modes, bounded bank binding & voice queries, queued triggers/controls/sustain/effects, `cellSnd3Synthesis`/`SynthesisEx`, plus opaque-context stub checks; then plays a short melody through an audio port); prints `SND3_3_OK` |  |
| `hello-snd3-4` | `libsnd3.a` Batch 4 SMF sequencer core (Format 0 & Format 1 playback in 2ch/4ch modes, pause/resume with CC 64 sustain, stop, looping, tempo delta, live velocity/pan/panEx/pitch, channel mute controls, keyOnID lookup, `SetHdId`; then plays a short melody through an audio port); prints `SND3_4_OK` |  |
| `hello-snd3-5` | `libsnd3.a` Batch 5 public SMF API & internal core/SMF wrappers (queued `cellSnd3SMF*`, `playChannelBit` polarity, direct `_cellSnd3SMF*`, internal `_cellSnd3*` core wrappers, and `cellSnd3SMFBind` stub check; then plays a short melody through an audio port); prints `SND3_5_OK` |  |
| `hello-mstream-1` | `libmstream` batch 1: three PCM streams through the mixer (two tones, a chord, pause and resume, a fade), with stream positions, refill callbacks and status checked; `-DMSTREAM_SPURS=ON` uses the SPURS initializer instead of the SPU thread; prints `MSTREAM1_OK` | console (both initializers) |
| `hello-mstream-2` | `libmstream` batch 2: routable streams (SetSub refusal, SetRouting / GetRouting / GetRoutingMask, circular-route refusals), a pitch sweep with per-period byte accounting, an envelope with a release rate (GetCurrentEnv, CELL_MS_KEYOFF fade-to-OFF) and priority-bank muting (a muted stream keeps advancing); `-DMSTREAM_SPURS=ON` uses the SPURS initializer; prints `MSTREAM2_OK` |  |
| `hello-mstream-effects` | `libmstream` SPU effects: a feedback echo on a stream (samples domain) and a low-pass on a bus (frequency domain), loaded with `cellMSDSPLoadDSPFromMemory`; bus domains named with `cellMSCoreRoutingInit`, an auto-close stream that stays open while the echo sounds (FINISHEDDRY then CLOSESTREAM); prints `MSTREAMFX_OK` | console (SPU thread, ILP32 and LP64) |
| `hello-mstream-ready-effects` | The effects that come with `libmstream` (distortion, soft clip, ring modulator, filter, compressor, delay), linked as objects and played one after the other on a stream or a bus; checks the energy of each; prints `MSTREAMREADY_OK` |  |
| `hello-mstream-bus-effects` | The effects of `libmstream` for the channels of a bus (parametric and graphic equaliser, level meter, two compressors, send and return with a shared echo), linked as objects and played one after the other; checks the energy and the balance of each; prints `MSTREAMBUS_OK` |  |
| [`hello-mstream-vag`](hello-mstream-vag/README.md) | VAG files as `libmstream` streams: loops made with the second buffer, notes that close themselves, up to 30 at once, and an echo effect of its own on a bus; compares every sample with a decoder on the PPU first; `-DMSTREAM_SPURS=ON` uses the SPURS initializer; ends `MSTREAMVAG_OK compared=N difference=D ended=E` | RPCS3 (ILP32 and LP64) |
