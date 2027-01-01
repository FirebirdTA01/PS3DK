# hello-ppu-cellgcm-sysinfo

Calls every `gcm*` / `cellGcm*` system-query function that had no definition
in the SDK and judges the ones whose result can be predicted: allocation and
report queries, tile and ZCULL bind/read-back, address translation, flip
state.  Twelve gated checks; the screen is GREEN when all of them pass and RED
otherwise, and the failing check indices are printed and drawn so a headless
capture still names them.  A short draw loop at 60 Hz supplies real flips for
the flip-time check.

## What it leaves behind on a PS3

At the end it sets the VBlank and the SecondV frequency to 59.94 Hz
(`gcmSetVBlankFrequency(1)`, `gcmSetSecondVFrequency(1)`, source/main.c) and
does not put them back.  On a PS3 the setting stays after the program ends,
and programs that use `cellGcmSetFlipImmediate` are then refused with
0x802100ff until the frequency is set back or the PS3 is restarted.
