# sysutil/

cellSysutil callback surface, modal dialogs, system parameters, savedata,
gamedata, screenshot, ap, l10n.  These all go through the PSL1GHT runtime
today with cellSDK-named forwarders; samples that need a
non-PSL1GHT-backed library pull one of the nidgen-built stub archives.

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-sysutil-cb` | `cellSysutilRegisterCallback` / `Check` / `Unregister`; FNIDs 0x9d98afa0 / 0x189a74da / 0x02ff3c1b | **green** + RPCS3 runtime-verified (XMB events delivered) |
| `hello-ppu-msgdialog` | `cellMsgDialogOpen2` Yes/No dialog; FNIDs 0xf81eca25 / 0x7603d3db / 0x62b0f803 | **green** + RPCS3 runtime-verified |
| `hello-ppu-sysparam` | `cellSysutilGetSystemParam{Int,String}` — language / nickname / date / timezone round-trip; FNIDs 0x40e895d3 / 0x938013a0 | **green** + RPCS3 runtime-verified |
| `hello-ppu-savedata` | `cellSaveDataAutoSave2` — full stat + file callback dance writing a 256-byte payload; FNID 0x8b7ed64b | **green** + RPCS3 runtime-verified (PARAM.SFO + SAVEDATA.BIN land) |
| `hello-ppu-gamedata` | `cellGameBootCheck` + `ContentPermit` + `GetParam{Int,String}`; FNIDs 0xf52639ea / 0x70acec67 / 0x3a5d726a / 0xb7a45caf | **green** + RPCS3 runtime-verified |
| `hello-ppu-screenshot` | `cellScreenShot{Enable,Disable,SetParameter}` backed purely by `libsysutil_screenshot_stub.a`; FNIDs 0x9e33ab8f / 0xfc6f4e74 / 0xd3ad63e4 | **green** + RPCS3 runtime-verified (loader resolved the SPRX cleanly) |
| `hello-ppu-ap` | `cellSysutilApGetRequiredMemSize` + `Off` over `libsysutil_ap_stub.a`; FNIDs 0x9e67e0dd / 0x3343824c / 0x90c2bb19 | **green** + RPCS3 runtime-verified (returns expected 1 MiB container size) |
| `hello-ppu-sysutil-queries` | License area, Remote Play status and volume, boot game info, HOME export path and paired Bluetooth devices through the new sysutil headers; loads and unloads each system module | **green** + RPCS3 runtime-verified |
| `hello-ppu-l10n` | `cellSysmoduleLoadModule(CELL_SYSMODULE_L10N)` + `eucjp2sjis()` — 165-export libl10n scaling test for the nidgen-archive pipeline | **green** + RPCS3 runtime-verified (all four EUC-JP→SJIS conversions match) |
| `hello-ppu-input-combined` | Pad + keyboard + mouse polled in one loop; hot-plug on port 0 of each surface printed as it happens; any failed init, callback, read or shutdown call ends the run in FAIL (exit 1), while absent devices, idle frames and a confirmed unplug during a read are normal (`README.md`) | builds both ABIs; RPCS3 run of this revision pending; hot-plug needs a console |
| `hello-ppu-avc` | `cellSysutilAvc*` (legacy AVC voice-chat panel) surface validation: Load the panel, query show / mute / layout / volume, Unload |  |
| `hello-ppu-avc2` | `cellSysutilAvc2` (AVC2 voice-chat panel) init-param + surface-call validation via `sysutil_avc2_stub` |  |
| `hello-ppu-bgm` | `cellSysutil*BgmPlayback` (system-BGM) control surface: enable / disable / fade via the BGM-playback API |  |
| `hello-ppu-cellfs` | `cellFs` file-system surface validation: open / write / stat / read / memcmp / unlink round-trip of a small payload in `/dev_hdd0/tmp` |  |
| `hello-ppu-face` | `cellFaceDetection` surface validation: `cellFaceDetectionGetDictEa` + the face-detection call API |  |
| `hello-ppu-font` | `cellFont` surface validation: `cellFontInitializeWithRevision` / `GetRevisionFlags` + the font API |  |
| `hello-ppu-gamecontent` | `cellGame*` surface validation: all 17 entry points backed by `libcellGame_stub` |  |
| `hello-ppu-imejp` | `cellImeJpUtility` surface validation: all 41 entry points in `libsysutil_imejp_stub` |  |
| `hello-ppu-key2char` | `cellKey2Char` surface validation: all 5 entry points in `libcellKey2char_stub` |  |
| `hello-ppu-keyboard` | `cellKb` keyboard input surface: `<cell/keyboard.h>` end-to-end (`CellKeyboardInfo` / `Key` / data polling) |  |
| `hello-ppu-mouse` | `cellMouse` input surface: `<cell/mouse.h>` (`CellMouseInfo` / `ButtonState` polling) |  |
| `hello-ppu-mouse-datalist` | buffered mouse input: `cellMouseGetDataList` (every sample queued since the last call), `cellMouseGetRawData`, `cellMouseInfoTabletMode`; polls port 0 for 5 s and prints the summed motion; ends `MOUSELIST EXIT clean` with or without a mouse | RPCS3 run clean |
| `hello-ppu-msgdialog-3d` | the stereoscopic-3D "remove glasses" warning splash via `cellMsgDialogOpen2` (3D button type) |  |
| `hello-ppu-msgdialog-errcode` | `cellMsgDialogOpenErrorCode`: an error-code dialog that displays a formatted code + OK / Cancel |  |
| `hello-ppu-msgdialog-progressbar` | the progress-bar dialog via `cellMsgDialogOpen2` + `cellMsgDialogProgressBarInc` / `Set` |  |
| `hello-ppu-msgdialog-string` | a text-only dialog via `cellMsgDialogOpen2` with `TYPE_BUTTON_TYPE_NONE` |  |
| `hello-ppu-music-decode2` | `cellMusicDecodeUtility` v2 surface validation: all 10 v2 entry points |  |
| `hello-ppu-osk` | bring up the on-screen keyboard and drive the extended layout / key-options entry points (`oskSetLayoutMode` / `oskSetKeyLayoutOption`) |  |
| `hello-ppu-osk-ext` | `cellOskDialogExt*` extended-OSK validation: the 17-entry ext surface |  |
| `hello-ppu-pad` | `cellPad` API validation via the nidgen stub archive: `Pad*` (init / info / data / actuator) end-to-end |  |
| `hello-ppu-png` | decode a PNG via `cellPngDec` and display it via RSX (the decoder in `libcellPngDec_stub`) |  |
| `hello-ppu-rtc` | `cellRtc` validation: load the `cellRtc` SPRX, exercise the commonly used entry points (date / time / timezone) |  |
| `hello-ppu-savedata-link` | link-only test of the full `cellSaveData` Cell-name surface (takes the address of every export to confirm they resolve) |  |
| `hello-ppu-savedata-list` | `cellSaveDataListSave2` validation: present the savedata list dialog, offer a delete, confirm |  |
| `hello-ppu-search` | `cellSearch` content-search validation: init / search-start / finalize |  |
| `hello-ppu-storagedata` | drive `cellStorageDataImport` / `Export` / `ImportMove` with sentinel paths (no removable media required) |  |
| `hello-ppu-subdisplay` | `cellSubDisplay` surface validation: every entry point in `libsysutil_subdisplay_stub` |  |
| `hello-ppu-sync` | `libsync` + `libsync2` validation: load `cellSync` + `cellSync2`, exercise the sync / mutex / semaphore / condition surface |  |
| `hello-ppu-sys-event` | Cell-named LV2 event-queue / event-port surface: the `sys_*` snake_case wrappers |  |
| `hello-ppu-syscache` | mount the per-title cache area on `/dev_hdd1` (`cellSysCacheMount`), read back the assigned size, then clear |  |
| `hello-ppu-sysconf` | open the audio-device configuration sub-dialog (`cellSysconfOpen`) and wait for its callback |  |
| `hello-ppu-videoout-info` | the `cellVideoOut*` device surface: `GetNumberOfDevice` / `GetDeviceInfo` / `GetState` / `GetConfiguration` round-trips |  |
| [`hello-ppu-xmb-icon`](hello-ppu-xmb-icon/README.md) | A package with an animated XMB icon: `ICON1.PAM`, made by `pamftool create` during the build from a generated video that comes with its script | package checked on the PC; playback on the XMB not tried yet |
