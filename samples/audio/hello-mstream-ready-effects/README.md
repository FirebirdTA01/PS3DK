# libmstream's ready-made effects

Plays one melody through each of the effects that come with `libmstream`:
distortion, soft clip, ring modulator, filter, compressor and delay, 2.5 seconds each, after
2.5 seconds of the plain sound.  Then the data ends and the echoes of the delay
fade.

## What it shows

- The effects are objects in `$PS3DK/ppu/lib/pic/multistream`
  (`mstream_dsp_<name>.ppu.o`).  `CMakeLists.txt` links them; the sample has no
  SPU program of its own.
- An effect is loaded once with `cellMSDSPLoadDSPFromMemory`, put into a slot
  with `cellMSCoreSetDSP`, set up through the slot's parameters with its own
  `cellMSFX...Init` call, and turned on with `cellMSCoreBypassDSP`.
- The filter and the delay take memory from the program, of the size their
  `GetNeededMemorySize` call gives.
- All but the compressor work on samples, so `cellMSCoreRoutingInit` names the bus
  that the stream plays into.
- The compressor works on frequencies, on the second bus.  It takes two slots that
  share one record: the first measures the sound, the second turns it down.

## Result

The program adds up the energy of the mixed sound for each effect and fails
unless it changes the way the settings say.  It prints `MSTREAMREADY_OK` and
exits by itself.
