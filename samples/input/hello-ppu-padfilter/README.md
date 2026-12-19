# Smooth the pad motion sensors

`libpadfilter` (`cell/padfilter.h`) is a low-pass filter for the 10-bit motion
sensor values of a DualShock 3. This sample:

1. filters a fixed, jittering signal with each of the three cutoffs and checks
   that the jitter is gone (`PADFILTER_OK`); no controller is needed;
2. turns on the sensors of pad 0 and, for ten seconds, prints raw and filtered
   X, Y, Z and G values about once a second.

It then exits by itself with `PADFILTER_DONE failures=0`.

Keep one `CellPadFilterIIRSos` per axis and pass it every new reading. A lower
cutoff is smoother but follows a movement later. See
[libpadfilter](../../../docs/sdk/libpadfilter.md).
