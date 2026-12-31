# vag-gui

`vag-gui` makes VAG sounds in a window. Open a WAV or AIFF file, cut it to size, set a
loop, hear the encoded result, and export it.  It uses the encoder and decoder of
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

Use **Open...**, Ctrl+O, or drop a file on the window. The editor recognizes
`.vagproj` by its extension and sounds by their contents.

- **WAV**, **AIFF** and **AIFF-C** inputs use 16-bit PCM with one or two channels.
  AIFF-C accepts `NONE` and `sowt`.
- **VAG** files can be played and exported as a WAV file or as a new VAG with another loop or
  name.  Its samples can be [edited](#edit) too.

The first card shows the channels, the sample rate, the length and the waveform
of each channel.  When a file cannot be opened, the message
is in the status bar and the open sound stays.

Before another file is opened or the window closes, `vag-gui` asks when changes would
be lost, and names them: the edits, the loop, or both.  It asks when the samples or a
loop that you have set are neither in the opened file nor in the last VAG or the last
WAV that you exported.  A VAG with a loop ends at the loop end: new sound behind it
is not in that file, and the question says so. A WAV holds it, but no loop.
For a sound opened directly, changing the name alone or moving the loop as
part of an edit does not trigger a separate warning.

## Save a VAG project

Open a WAV or AIFF sound, select VAG output and choose **Save project** beside
**Export**. Choose a folder that contains the output folder or is the
output folder itself. The source must be on the same drive. **Save as...** in the export card
keeps the sound and output locations and writes the paths relative to the new
project. Saving to the open project asks for confirmation only if the file
has changed on disk. **Save as...** asks before replacing an existing file.
**Export** and Ctrl+S still write the sound files.

The `.vagproj` file keeps the input path, output name and folder, VAG header
name, optional header rate and loop. For stereo, one output name gives the
`_L.vag` and `_R.vag` pair. Use a name ending in lowercase `.vag` for mono.
You can build the same files with [`vagconv build`](vagconv.md). A missing
output folder below the project is created on export.

Open or drop a `.vagproj` to continue working on it. A header rate supplied
by the project changes the playback speed without resampling. The sound
card shows both rates. The editor keeps a stored or whole-sound loop when
you leave it unchanged. Moving an endpoint saves an explicit range.
Switching off an active loop saves `none`. The editor asks before dropping
unsaved project settings, even after you export the VAG.

A project contains no audio, edit history, selection, zoom or playback
position. It cannot reproduce cuts, effects, crossfades, a stereo mixdown
or resampling. Undo those edits or export a new WAV and open that file
before saving a project. For VAG input, export and reopen a WAV first.
If the source sound has changed on disk, saving stops. Use **Reload**
to reopen it after preserving any work you want to keep.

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

## Edit

| To | Do |
|---|---|
| Cut, copy | **Cut** or Ctrl+X, **Copy** or Ctrl+C |
| Paste | **Paste** or Ctrl+V: in the place of the selection, or at the cursor |
| Delete the selection | **Delete**, Del or Backspace |
| Keep only the selection | **Trim** or Ctrl+T |
| Put in silence | **Insert silence**, with the number of samples beside it: in the place of the selection, or at the cursor |
| Undo, redo | **Undo** or Ctrl+Z, **Redo** or Ctrl+Y or Ctrl+Shift+Z |

An edit changes all channels.  What was put in is selected afterwards.  At least
one sample must stay.  While a text or number field has the focus, the keys work
in that field and not on the sound.

The opened file is never changed; **(edited)** behind its name says that the sound
differs from it.  **Export** writes the edited sound.

Copied samples stay when another file is opened, so they can be pasted there.  The
sample rates must be the same, because the samples would play at another pitch;
nothing is converted.  Mono samples go to both sides of a stereo sound, and stereo
samples become the middle of both sides in a mono sound.  Other programs get only a
short text from the clipboard, not the sound, and sound from them cannot be pasted.

Undo also brings back the loop and the selection from before the step.  Setting a
loop or a selection is no step of its own.  Up to 512 MB of old samples are kept;
then the oldest steps are forgotten, but the last one can always be undone.

The loop moves with its samples.  What is pasted exactly at one of its ends is
outside of it.  The status bar says when samples inside the loop have changed, or
when nothing of it is left and it was switched off.  After an edit the ends are often
no multiples of 28 any more.  They are not rounded: the fields show the valid values
as below, and until you choose one the waveform shows no loop and the export as VAG
is off.  Further edits are possible meanwhile.  Only a loop that makes no sense, such as
an end before the start, must be corrected or switched off before the next edit.

An edited VAG is encoded again from its decoded samples.  How much quality that
costs depends on the [blocks](#whole-blocks-of-a-vag); the window says which it is.
The export then proposes a VAG.  It
has another file name, because the opened file is never written.  Undo back to the
opened samples gives the file as it was.

### Whole blocks of a VAG

A VAG file holds blocks of 28 samples.  An edit in whole blocks keeps the later
samples aligned.  The sound can change slightly near the edit and at the start
of a loop.  An edit that moves the sound off its blocks compresses everything
after it a second time.

So with an opened VAG the switch **Whole blocks** is on.  The selection and the
cursor go to multiples of 28 samples, with the mouse and with numbers, and so does
the length of **Insert silence**, which is then at least 28.  The end of the sound
can always be selected.  Leave it on unless you need an exact place, and switch it off
for that.  It is on again for the next VAG.  A WAV has no such switch, because its
samples are encoded for the first time.  The loop ends keep their own rule.

What you paste is never made longer or shorter.  When it moves the sound off its
blocks, the window warns until the blocks are right again: after undo, or after
another edit that puts the sound back on them.  Samples that were copied from a VAG
with the switch off are compressed a second time themselves, and the window does not
notice that.  With **WAV** chosen for the export there is no warning, because nothing
is encoded.

## Effects

The card **Effects** changes the selected samples, or the whole sound when nothing is
selected; the card says which.  Every effect works on all channels, keeps the length
and the place of the loop, and is one step to undo.

| Effect | What it does |
|---|---|
| Fade in, Fade out | from silence to the full sound, and back |
| Reverse | plays it backwards |
| Mute | silence in the same place |
| Invert | turns the waveform upside down |
| Remove DC offset | moves each channel so that its mean is 0 |
| Change volume | -60 to +24 dB |
| Normalize | the loudest sample gets the level beside the button; the balance of the channels stays |

**Stereo to mono** is there for a stereo sound.  It makes one channel, the middle of
both, always of the whole sound, also with a selection; a VAG export is then one file
instead of a pair.  What is opposite on the two sides cancels out: a sound with a turned
side becomes silent.

The card shows how loud the sound is now and with the chosen volume; 0 dB is the
loudest that 16 bits can hold.  While the chosen volume is too loud, the card warns and
**Change volume** is grey.  Take a lower value, press **Loudest without clipping**, which
puts in the highest value that fits, or switch on **Allow clipping**.

**Remove DC offset** can also make samples too loud.  Then it is refused after the click,
with the number of these samples, and nothing changes.  With **Allow clipping** on, the
status bar says how many samples were cut off.  Without clipping, a second click finds
nothing to remove.

An effect on an opened VAG compresses the changed samples a second time, and they lose
some quality; the window says so.  Use the source WAV for it if you have one.  The
window does not notice changed samples that are copied to another place.

**Change sample rate** gives the whole sound another rate, from 1000 to 192000 Hz.  It
plays as long and as high as before.  Tones above half of the lower rate get lost, and
those just below it, in the last tenth, get weaker.  Peaks can become a little louder;
what would clip is refused unless **Allow clipping** is on.  The sound still begins with
its first sample, and a part of a sample at the end becomes a whole one.  A long sound
takes a while; until it is done, the sound cannot be edited, played or exported.

One of the two rates can be at most 400 times the other.

The loop ends go to the nearest multiples of 28.  The window says before the click where
that is, and whether it is exactly the same place.  When both ends would land on the same
block, the loop goes off.  If they are not exactly the same place, the loop no longer
fits its wave exactly, and the join can click; **Crossfade the join** can help.  An
opened VAG is compressed a second time as a whole.

## Set a loop

Switch on **The sound repeats** and type the start and the end in samples.  Both
must be multiples of 28, one block, as for `vagconv encode --loop`.  A wrong value
is never rounded: the field turns red, and the valid values beside it are offered
as buttons.  When encoding a new loop, the window shows how many samples after
the loop end will be left out.  Saving an opened VAG with its original samples,
rate and loop keeps all its blocks, including any after the end flag.

The ends can also be dragged in the waveform.  They then go to the nearest block, and
at least one block stays between them.

When the sound clicks at the jump from the loop end to the start, **Crossfade the join**
can help.  It mixes the last samples of the loop with as many samples before the loop
start: first mostly the old ones, at the end only those from before the start, so that
the jump goes on as the sound did there.  The start and end numbers of the loop stay.
A fade as long as the loop changes all of it.  A loop hardly changes when both parts
are already alike.

10 ms are proposed; the samples must be there before the start and inside the loop.  A
second click fades the same samples once more; to try another length, undo first.
In an opened VAG the changed samples are compressed a second time, as with every
effect.

## Listen

| Button | Plays |
|---|---|
| Play selection | The selected samples as they are, once |
| Play from cursor | The same from the cursor to the end, when nothing is selected |
| Play source | The sound as it is, with your edits; not for an unedited VAG |
| Play encoded | The encoded sound from its start, on through the loop until **Stop** |
| Play loop join | The same, from one second before the loop end |

The space bar starts the first of these and stops whatever plays.  While a sound
plays, the waveform moves on with it, unless you have scrolled away.

The preview decodes the encoded blocks and goes on through the loop with the two
samples that the prediction needs, as `libsnd3` does.  The first samples after a
jump can therefore differ from the first pass.  When a loop clicks at the join,
move its ends to places where the wave has the same height and direction, or use
**Crossfade the join**.  Sample rates above 384000 Hz are not played.

This is a preview in software.  What the PS3's sound hardware does at the jump was
not measured.  The sound is also converted to the rate of the PC's sound device.

Without a sound device the buttons give a message; everything else works.  An edit
of the samples stops the preview.  A new loop does not change a preview that is
already playing; press the button again.

## Export

**Export** or Ctrl+S.  The last card lists the files before they are written:

| Format | Files |
|---|---|
| VAG, mono | `NAME.vag` |
| VAG, stereo | `NAME_L.vag` and `NAME_R.vag`, with the same loop and name |
| WAV | `NAME.wav`, also for stereo |

A **VAG** is encoded, has the loop, and ends at the loop end.  A **WAV** holds all samples
as they are, also those behind the loop end, but not the loop; the window says so.
To keep a sound for later work, export it as both.  VAG is proposed, except for an
unedited VAG, where it is WAV.  Your choice stays until the next file is opened.

To change only the loop or the name of a VAG, open it, set them and choose VAG.
With the original loop, the sound blocks stay exactly as they were, even if you
rename the sound. A new loop can change the sound slightly from the loop start
on to reduce clicks on repeats.

`NAME` is proposed from the opened file.  When the export would write over that file, it
is `NAME_edited`.  A name that you type stays.  While **Export** is grey, a hint on
the button says why.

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
