# pamf-gui

`pamf-gui` shows in a window what [`pamftool`](pamftool.md) does with PAMF
(PlayStation Advanced Media Format) files: make one from a video and a sound, look
into one, and rebuild one with other streams.  It uses the library of `pamftool`.
The format and its rules are described there.

**This version cannot write files yet.**  The main button of each task is grey.  The
window checks the inputs and shows what is wrong with them; use `pamftool` to write
the file.

Source: `tools/pamf-gui` (Rust workspace).

## Install and start

The Windows SDK zip ships `%PS3DK%\bin\pamf-gui.exe`.  On Linux
`scripts/build-sdk.sh` installs it as `$PS3DEV/bin/pamf-gui` and
`$PS3DK/bin/pamf-gui`.  It needs a desktop with OpenGL, and no sound device.

```
pamf-gui [FILE]
pamf-gui --version
```

FILE is a PAMF to look into, or an H.264 file to make one from.  `--version` (or
`-v`) opens no window.  The exit status is 2 for a wrong argument or when no window
can be opened.

## Files

Use the buttons, **Open...**, Ctrl+O, or drop files on the window.  A dropped file
goes to the task that is shown: a `.wav`, `.pcm` or `.lpcm` file becomes the sound of
**Create**, and any other file its video.  In **Rebuild** each file fills the first
row that has none.  A `.pam` or `.pamf` file is the template in **Rebuild**, and
otherwise opens in **Inspect and extract**.  Files are only read.

Several files can be dropped together: a video and a sound, or the streams of a
template that is open.  Drop a PAMF alone.  When the files do not fit, the status bar
says why, and nothing changes.

Large files are read beside the window.  The status bar names the file, and
**Cancel** throws the result away; a read that has begun may still finish unseen.  The other tasks can be used meanwhile.  Opening a PAMF
needs a little more than twice its size in memory for a moment, and its size
afterwards.  When a large part of that cannot be had, the card says so and the window
goes on.

## Create

The video is H.264 of the Main or High profile, progressive, 4:2:0.  The card shows
its size, profile and level, frame rate, number of pictures and entry points, and the
longest way from one entry point to the next.  The sound is not needed.  It has
48000 Hz, 16 bit and two channels, and is a WAV file, which is converted, or raw LPCM
with the high byte first.

The frame rate comes from the video, or from the list when the video states none.
The mux rate counts 50 bytes per second; the window shows the bytes per second
beside it.  Whether it is high enough shows only when the file is made.

Playback of these files on a PS3 was not tested yet.

## Inspect and extract

One card shows the header, and one card each stream: its kind, size, facts and entry
points.  A value marked **not known** is shown as it is in the file, because its
meaning is not known.  **Size** is the size that the video itself states too.  When
the header and the video do not agree, the card shows the coded size and the raw
crop instead.

The boxes choose the streams to extract.  Each stream keeps its number in the file
name, also when others are left out.

## Rebuild

The template gives the times, the packs and the entry points; only the bytes of the
streams are replaced.  Every stream needs a file of exactly the same size.  **Up** and
**Down** move the files between the rows; the streams of the template keep their
places.

What the window can and cannot find out about a file:

- H.264 and MPEG-2 have a header.  Their rows take only a file that begins with one
  that can be read.
- Raw sound (LPCM, ATRAC3plus, AC-3) has no mark that tells its kind.  Its rows refuse
  only what can be read as H.264, MPEG-2 or WAV.  An ATRAC3plus file in the row of an
  AC-3 stream is not noticed.
- A file that begins with the same bytes as the stream of the template is never
  refused for its kind.
- An equal size does not prove that the packets inside have the same sizes and places.

- H.264 that begins with another unit than its SPS or an access unit delimiter counts
  as not readable, and so does MPEG-1.

Rebuild and extraction were checked with H.264 and LPCM only.
