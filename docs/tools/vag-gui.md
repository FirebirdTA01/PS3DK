# vag-gui

`vag-gui` makes VAG sounds in a window: open a WAV file, set a loop, hear the
encoded result, and export it.  It uses the encoder and decoder of
[`vagconv`](vagconv.md), so both write the same files.  The format, the loop
rules and the quality are described there.

Source: `tools/vag-gui` (Rust workspace).

## Install and start

The Windows SDK zip ships `%PS3DK%\bin\vag-gui.exe`.  On Linux
`scripts/build-sdk.sh` installs it as `$PS3DEV/bin/vag-gui` and
`$PS3DK/bin/vag-gui`.  Building it on Linux needs the ALSA headers
(`libasound2-dev`); running it needs a desktop with OpenGL and `libasound.so.2`.

```
vag-gui [FILE]
vag-gui --version
```

`--version` (or `-v`) opens no window and no sound device.  The exit status is 2
for a wrong argument or when no window can be opened.

## Open a sound

Use **Open...**, Ctrl+O, or drop a file on the window.  The content decides what
it is, not the name:

- **WAV**: PCM 16-bit, one or two channels.  It is encoded to VAG.
- **VAG**: played, and exported as a WAV file.  It is not encoded again, so its
  loop and name can be read but not changed.

The first card shows the channels, the sample rate, the length and the waveform
of each channel.  When a file cannot be opened, the message
is in the status bar and the open sound stays.

## Look at the waveform and select

| To | Do |
|---|---|
| Zoom in and out | **In**, **Out**, Ctrl+1, Ctrl+3, or Ctrl with the wheel at the pointer |
| Zoom to the selection, show everything | **Selection** or Ctrl+E, **Whole sound** or Ctrl+F |
| Scroll | The bar below the waveform, or Shift with the wheel |
| Draw a quiet sound taller | **Taller**, **Flatter**, or Alt with the wheel |
| Set the cursor | Click; Home and End go to the start and the end |
| Select | Drag; Shift with a click moves the nearer end; Ctrl+A selects everything |
| Select by numbers | Type into **From** and **to**; both are counted in samples |

Close up, every sample is a dot; 16 samples are the closest view.  The ruler shows
seconds, and close up the numbers of the samples.  A selection from 100 to 200
holds samples 100 to 199.  The line below the waveform names the sample under the
pointer and its value.  Taller and flatter change only the picture.

The waveform cannot be edited yet.

## Set a loop

Switch on **The sound repeats** and type the start and the end in samples.  Both
must be multiples of 28, one block, as for `vagconv encode --loop`.  A wrong value
is never rounded: the field turns red, and the valid values beside it are offered
as buttons.  Sound behind the loop end is not written, and the window says how
many samples that is.

The ends can also be dragged in the waveform.  They then go to the nearest block, and
at least one block stays between them.

## Listen

| Button | Plays |
|---|---|
| Play selection | The selected samples as they are, once |
| Play from cursor | The same from the cursor to the end, when nothing is selected |
| Play source | The WAV file as it is |
| Play encoded | The encoded sound from its start, on through the loop until **Stop** |
| Play loop join | The same, from one second before the loop end |

The space bar starts the first of these and stops whatever plays.  While a sound
plays, the waveform moves on with it, unless you have scrolled away.

The preview decodes the encoded blocks and goes on through the loop with the two
samples that the prediction needs, as `libsnd3` does.  The first samples after a
jump can therefore differ from the first pass.  When a loop clicks at the join,
move its ends to places where the wave has the same height and direction.  Sample
rates above 384000 Hz are not played.

This is a preview in software.  What the PS3's sound hardware does at the jump was
not measured.  The sound is also converted to the rate of the PC's sound device.

Without a sound device the buttons give a message; everything else works.  An edit
does not change a preview that is already playing; press the button again.

## Export

**Export** or Ctrl+S.  The last card lists the files before they are written:

- a mono WAV gives `NAME.vag`;
- a stereo WAV gives `NAME_L.vag` and `NAME_R.vag`, with the same loop and name;
- a VAG gives `NAME.wav`, one pass of the sound.

**Name in the file** is the name in the VAG header, up to 16 bytes.  A longer one is
refused, not cut.

A file that exists is marked, and the window asks once, with the names, before it
replaces anything.  Everything is encoded and on the disk under temporary names
before the first old file is touched.  When a step fails, the old files are put
back, both of them for a pair.  The opened file itself is never written.

Only the file that you were asked about is replaced.  When another program has put
a different file or a folder there since, the export stops and leaves it alone.
Only a change in the very short time between the last check of a file and its
replacement cannot be noticed.  If
the old file then cannot go back to its place, the message names its copy, a file
`.NAME.NUMBER.old` in the same folder.  The message of a failed export stays at the
top of the window until you dismiss it.
