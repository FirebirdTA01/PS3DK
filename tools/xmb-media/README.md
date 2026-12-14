# xmb-media

Validate and convert the XMB image assets of a PlayStation 3 package:
the icon shown next to a game/app entry, the overlay picture, the
background picture, and the 4:3-screen overlay.

## Commands

    xmb-media check <dir or files>        # report each present asset
    xmb-media convert <input> --as ICON0|PIC0|PIC1|PIC2 [-o <out>] [--force-alpha]
    xmb-media layout <dir> --package-root <package root> [--force]

Running the binary with **no arguments** opens the GUI: an XMB preview
for every PS3 output mode (1080p, 720p, 576p, 480p and anamorphic
wide-SD, each 16:9 or 4:3) with a live check of the loaded folder's
assets.  Drag a folder onto the window or use "Open folder..." to load
it.  Any command-line arguments keep the tool command line only, so
`xmb-media.exe check .` works in a terminal.

`check` exits 0 only when every present asset conforms: exact pixel
dimensions, PNG format.  Files whose name is not one of the four XMB
assets are ignored when scanning a directory, and refused when named
explicitly.

`convert` accepts PNG, JPEG or BMP inputs, scales the input to cover the
asset's exact size (keeping its aspect ratio, centre-cropping the longer
axis) and writes a conforming PNG.  The source's alpha state is kept:
an RGB source produces an RGB PNG (colour type 2), an RGBA source an
RGBA PNG (colour type 6); `--force-alpha` upgrades an RGB source to
RGBA.  Retail XMB assets are commonly RGB (colour type 2), so the
default keeps that.

`layout` copies the files from `dir` into the **package root** — the
directory PARAM.SFO sits in (PS3_GAME/ for a disc, the title directory
for a digital release; NOT its USRDIR) — upper-casing the file names to
the XMB spelling.  It refuses to overwrite a file that already exists
there unless `--force` is given.

## Expected formats

| Asset    | Size      | Role on the XMB                       |
|----------|-----------|------------------------------------------|
| ICON0.PNG | 320x176  | content icon (mandatory)                 |
| PIC0.PNG  | 1000x560 | overlay picture, 16:9 screens            |
| PIC1.PNG  | 1920x1080| background picture                       |
| PIC2.PNG  | 310x250  | overlay picture, 4:3 screens             |

Source: the PS3 dev wiki's content-information-files page
(https://www.psdevwiki.com/ps3/Content_Information_Files), which lists
these pixel sizes for game, disc and savedata content.  That page was
read through the Internet Archive's copy of the site (the live site sits
behind a JavaScript challenge); the archived snapshot used is
web.archive.org/web/20260706003826/https://www.psdevwiki.com/ps3/XMB
and its companion page.

The same page states that the audio assets SND0.AT3 and ICON1.PAM are
limited to 2.4 MB each, and that "the sum of the sizes of SND0.AT3 +
ICON1.PAM cant be higher than 2.4MB" (archived snapshot above).  2.4 MB
is 2 516 582 bytes; the wiki rounds it, so this tool treats 2 516 582
bytes as the ceiling for either audio slot and for their sum.

### Where the sources disagree

The task this tool was written for described PIC2.PNG as a "4:3 SD
background".  The wiki page above lists PIC2.PNG as 310x250, an
*overlay* picture shown instead of PIC0 on 4:3 screens, and lists no
separate 4:3 background asset at all.  This tool follows the wiki: 310x250.
If console verification shows the XMB expects a different size for PIC2,
change the one entry in `ASSETS` in `src/lib.rs`.

The wiki also lists language-specific variants (ICON0_xx.PNG, PIC0_xx.PNG,
...) with the same pixel sizes; `check` matches those by their base name
only when the exact file name is one of the four, so localized variants
are not checked (they are copied through by `layout`).

## Dependencies

* `image` 0.25 — MIT OR Apache-2.0 (dual-licensed per crates.io).
* `clap` 4.5 — MIT OR Apache-2.0.
* `anyhow` 1.0 — MIT OR Apache-2.0.
* `same-file` 1.0 — MIT OR Unlicense (file identity: inode on Unix, file
  index on Windows; no size/mtime heuristic).
* `ps3dk-version` (path, this workspace) — MIT.
* GUI (built with the `gui` feature, default for desktop builds):
  `eframe`/`egui` 0.29 — MIT OR Apache-2.0 (dual-licensed per crates.io),
  `rfd` 0.15 — MIT OR Apache-2.0, `ps3dk-ui` (path, this workspace) — MIT,
  `cpal` 0.15 (audio preview) — Apache-2.0.
  The GUI shares the look of the SFO editor and the other host tools.
  On Linux the audio preview needs the ALSA development files to build
  (`libasound2-dev` and `pkg-config` on Debian and Ubuntu).
  `--no-default-features` builds the command-line tool without the GUI or
  audio.

All permissively licensed; nothing GPL.

## Tests

    cargo test -p xmb-media

Unit tests cover each rule (exact size, PNG format, alpha reporting);
the integration test in `tests/cli.rs` drives the real binary over
generated fixtures, including the negative cases (wrong size, wrong
format, unknown asset name, missing directory, mixed-case file names,
non-PNG output extension, same-file layout).