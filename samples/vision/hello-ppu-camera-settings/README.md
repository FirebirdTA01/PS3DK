# Eye settings, live

The Eye's picture with an on-screen panel listing its settings and the value
the camera reports for each, adjustable with the controller.

| Control | Action |
|---|---|
| D-pad up / down | select a setting |
| D-pad left / right | change it: switches toggle, values step by 1 (8 with L1 held, 64 with R1 held); held down, a value keeps stepping after a short delay |
| Display row, left / right | Native 640x480, Fit 4:3 (full height), Fill (zoom to the full width, cropped), Stretch (full screen) |
| START | exit |

The settings are gain, exposure, brightness, saturation, red / blue / green
gain, gamma, auto exposure, auto gain, auto white balance, backlight
compensation, LED and mirror. A setting the camera does not accept shows
`n/a`. Every change is `cellCameraSetAttribute` followed by
`cellCameraGetAttribute`, and the panel shows the value read back; a change
the camera does not keep is counted and fails the run. While an auto mode is
on (auto exposure, auto gain or auto white balance) the camera overrides the
matching manual values straight away, and the panel marks them `(auto)`:
turn the auto mode off first to set them by hand.

At startup each numeric setting's range is measured on the camera (the
largest value it keeps, found by setting probe values and reading them back
with the auto modes off) and the panel allows that full range, shown as
value/max. Every accepted setting is then round-tripped once (set to a
neighbouring value, read back, restored), also with the auto modes off. The
run ends on START or when quit from the XMB; with no controller input it also
ends after a minute (`SETTINGS_IDLE_US`), so an unattended run finishes on its
own, and the first controller input removes that limit.

Capture and YUV conversion are `hello-ppu-camera`'s (`eye_capture.c`,
`eye_yuv.c`, built from that sample's directory). `settings_display.c` puts
the picture on screen with the RSX scaled image transfer: the PPU writes each
frame to a staging buffer in IO-mapped main memory, and the transfer engine
copies it into the display buffer at the selected size (nearest-neighbour
1:1 for Native, linear filtering when scaled), clipped to the screen; both
display buffers are cleared when the mode changes. The panel is drawn into
the picture before it is scaled, using the 8x9 debug-font atlas (`panel_font.h`, the same data as libdbgfont's, kept in the sample so it builds from the packaged tree).

With no camera attached (RPCS3) the sample still exercises the display: a
generated test pattern with the panel is presented 20 frames in each display
mode, and it prints `CAMERA_SETTINGS_NO_CAMERA` with the number of modes that
presented every frame.

## Running in RPCS3

Enable **Write Color Buffers**. This sample 2D-blits into the colour buffer:
the RSX scaled image transfer (`cellGcmSetTransferScaleMode`
`CELL_GCM_TRANSFER_MAIN_TO_LOCAL` + `cellGcmSetTransferScaleSurface`) copies
each frame from the IO-mapped staging buffer into the back display buffer.
With the setting off, RPCS3 keeps the clear only in its GPU copy of the frame
and drops it when a 2D transfer writes into the colour buffer. That was
measured with the PSL1GHT `blitting` port (t_b29e06bf), not with this sample.
The same transfer path here should show nothing or garbage, but that has not
been run. An emulator result is not a hardware claim.

Markers:

- `SETTINGS_RANGE`: each numeric setting's measured range.
- `SETTINGS_CHECK`: the startup round-trip of each setting, and the count.
- `SETTINGS_INPUT` / `SETTINGS_IDLE`: the first controller input, or the idle minute ending the run.
- `SETTINGS_CHANGE`: each change from the controller, with the value read back.
- `SETTINGS_SUMMARY`: frames, changes, changes not kept, startup check, result.
- `SETTINGS_DISPLAY_MODE` / `SETTINGS_DISPLAY_TEST`: a display mode change, or the no-camera display test per mode.
- `CAMERA_SETTINGS_OK`, `CAMERA_SETTINGS_FAIL` with the reason, or `CAMERA_SETTINGS_NO_CAMERA` with the display test result.

Measured on a retail PS3 with the PlayStation Eye (2026-12-05):
`CAMERA_SETTINGS_OK` - all 14 settings accepted and round-tripped at startup;
ranges Exposure 0..65535, Gain, Brightness, Saturation and the colour gains
0..255, Gamma 0..1; an interactive run of nine minutes (15347 fresh frames)
with 405 changes from the controller, all kept, ended with START; unattended
runs end after the idle minute; holding left/right repeats, and all four
display modes were cycled at 1920x1080. RPCS3 reports no camera attached
(`CELL_CAMERA_ERROR_DEVICE_NOT_FOUND`), so the sample runs the display test
(20 frames in each of the four modes): `CAMERA_SETTINGS_NO_CAMERA display
test 4 of 4 modes`.

The startup logic (`settings_core.c`) reaches the camera only through
`sc_get` / `sc_set`; every value it changes is restored and confirmed by
reading it back, and a failed auto-mode disable, read or restore fails the
run. `tests/sdk/camera-settings-core-test.sh` runs it on the host against a
mock camera with injected faults.
