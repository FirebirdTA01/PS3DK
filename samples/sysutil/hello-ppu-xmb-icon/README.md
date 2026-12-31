# hello-ppu-xmb-icon

A program whose icon moves on the XMB.  While the icon is selected, the XMB
plays the file `ICON1.PAM` from the root of the package in place of the still
picture `ICON0.PNG`.

After installing a package built this way on a PS3, we saw the icon animate
on the XMB. We tested the dialog separately by starting the program through
the PS3DK loader. The message appeared and pressing OK returned us to the
loader. We did not start the repaired program from the installed package.

The sample keeps drawing and flipping buffers while the system displays
the message. It has no timer. Press OK or choose Quit Game on the XMB to exit.

## How the icon is made

| Step | File |
|---|---|
| `media/make_icon.py` draws 150 pictures and encodes them with `ffmpeg` and x264 | `media/icon.h264`, and the first picture as `media/ICON0.PNG` |
| The build runs `pamftool create` | `ICON1.PAM` |
| `ps3_add_pkg` copies it into the package, beside `PARAM.SFO` | `hello-ppu-xmb-icon.pkg` |

The results of the script are in the repository, so a build needs neither
Python nor `ffmpeg`.  Everything is drawn by the script and is free to use like
the rest of the samples.

To use a video of your own, replace `media/icon.h264`.  This one has:

- 320 x 176 pixels, square pixels, 30000/1001 pictures per second, 5 seconds;
- H.264 Main profile, level 2.1, progressive, 4 slices per picture;
- a keyframe every half second, no B pictures, at most 1.2 Mbit/s;
- access unit delimiters and repeated headers (`aud=1:repeat-headers=1`), which
  `pamftool` needs;
- no sound.  Sound in the icon needs ATRAC3plus, which `pamftool` cannot add
  yet.

Keep `ICON1.PAM` and `SND0.AT3` together below 2.4 MB (see
`tools/xmb-media/README.md`).  This icon has 80 KB.

## Build and check

```
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=<repo>/cmake/ps3-ppu-toolchain.cmake
cmake --build build
pamftool info build/pkg_files/ICON1.PAM
pamftool extract build/pkg_files/ICON1.PAM out     # out/stream-0.h264 equals media/icon.h264
pkg --list build/hello-ppu-xmb-icon.pkg            # ICON1.PAM is in the root
```

Install the package and select its icon.  The program itself shows one message.
