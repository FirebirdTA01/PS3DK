# PS3 Custom Toolchain — SDK library reference

Building code written for PSL1GHT: see [psl1ght-compatibility.md](psl1ght-compatibility.md).

Tracked ABI documentation for each shipped stub archive.

| Library | Module | Entry points | Docs |
|---|---|---|---|
| libio / libio_stub | Controllers (`cell/pad.h`, DualShock 3) | 6 used by the DS3 bench | [libpad.md](libpad.md) |
| libpadfilter | Low-pass filter for pad motion sensors (`cell/padfilter.h`) | 2 | [libpadfilter.md](libpadfilter.md) |
| libfiber_stub | CELL_SYSMODULE_FIBER (0x0043) | 48 | [libfiber.md](libfiber.md) |
| libusbd_stub | USB device driver framework | 70 (35 cell + 35 legacy) | [libusbd.md](libusbd.md) |
| libdmux_stub | PAMF stream demultiplexer | 20 | [libdmux.md](libdmux.md) |
| libsysutil_oskdialog_ext_stub | Extended OSK dialog | 17 | [libsysutil_oskdialog_ext.md](libsysutil_oskdialog_ext.md) |
| libsysutil_search_stub | Content-search utility | 21 | [libsysutil_search.md](libsysutil_search.md) |
| libmd5 / libsha1 / libsha224 / libsha256 / libsha384 / libsha512 | MD5, SHA-1 and SHA-2 digests | 6 libraries, 4 calls each | [libhash.md](libhash.md) |
| libsysutil photo_decode / photo_export / photo_import / video_export / video_upload / print / rec / remoteplay / game_exec / licensearea / cross_controller / sysconf_ext stubs | Small-surface sysutil query libraries | 50 across the twelve | [sysutil-queries.md](sysutil-queries.md) |
| np/common, np/ticket, np/tustorage, np/error, np/drm | NP (PSN) include-path forwarders | 5 forwards | [np-headers.md](np-headers.md) |
| libsys_crashdump_stub | Crash dump user log | 2 | [libcrashdump.md](libcrashdump.md) |
| libpamf_stub | PAMF container parser | 23 | [libpamf.md](libpamf.md) |
| libadec_stub | Audio decoder framework | 9 | [libadec.md](libadec.md) |
| libvpost_stub | Video post-processing | 5 | [libvpost.md](libvpost.md) |
| libatrac3plus_stub | ATRAC3+ audio codec | 23 | [libatrac3plus.md](libatrac3plus.md) |
| libatrac3multi_stub | Multi-channel ATRAC3 | 24 | [libatrac3multi.md](libatrac3multi.md) |
| libcelpenc_stub | CELP voice encoder | 9 | [libcelpenc.md](libcelpenc.md) |
| libcelp8enc_stub | CELP-8 voice encoder | 9 | [libcelp8enc.md](libcelp8enc.md) |
| libsail_stub | High-level multimedia framework | 119 | [libsail.md](libsail.md) |
| libsail_rec_stub | SAIL recording/muxing | 58 | [libsail_rec.md](libsail_rec.md) |
| libpngenc_stub | PNG encoder | 9 | [libpngenc.md](libpngenc.md) |
| libjpgenc_stub | JPEG encoder | 10 | [libjpgenc.md](libjpgenc.md) |
| libgifdec_stub | GIF decoder | 12 | [libgifdec.md](libgifdec.md) |
| liblv2 | LV2 syscalls 70-76, 141-142 | 9 | [lv2-timers.md](lv2-timers.md) |
| liblv2 | LV2 syscalls 300-312, 343, 351; 5 mmapper imports | 20 | [lv2-vm.md](lv2-vm.md) |
| libsheap (SPU) | Shared heap + 13 low-level internal primitives (`cell/sheap.h`) | 31 (18 public + 13 internal) | [libsheap.md](libsheap.md) |
| libsnd3 | Sound bank, queue, PPU synthesizer, voice manager, core API, and SMF sequencer (Batches 1-5, complete) | 175 implemented (+ 4 unsupported opaque-context stubs) | [libsnd3.md](libsnd3.md) |
| libmstreamThreadAT3 / ThreadMP3 / SPURSAT3 / SPURSMP3 | MultiStream audio mixer on an SPU thread or a SPURS task (`cell/mstream.h`), batch 1: PCM | 53 (52 per archive: one initializer each) | [libmstream.md](libmstream.md) |
| libm_sysnames | System C maths library export names newlib libm does not provide: f4fast vector forms + underscore twins, underscore accurate vector twins, underscore scalar fast forms (`libm_sysnames.h`) | 102 | [libm_sysnames.md](libm_sysnames.md) |
| libcontrol_console_ppu | Control console: connections, commands, pause/step, recurring tasks, batches, typed variables with validators, performance tables, TCP server (`cell/control_console.h`, `cell/console/plugins/variable_tracker.h`, `cell/console/plugins/performance_data.h`), batches 1-4 | 59 | [libcontrol_console.md](libcontrol_console.md) |
| liblv2 | Internal LV2 syscalls (batches 1-4: process, trace, event IPC, overlay, PRX, storage, gamepad ycon, io_buffer, RSX, bdemu) | 68 | [lv2-internal-syscalls.md](lv2-internal-syscalls.md) |
| librt | POSIX memory mapping (`sys/mman.h`): anonymous `mmap`/`munmap` over lv2 user memory, `mprotect`, `msync`, `madvise`, `mlock` | 10 | [posix-mman.md](posix-mman.md) |
| librt | System V IPC (`sys/ipc.h`, `sys/shm.h`): `ftok`, and the shared-memory calls reporting `ENOSYS` (lv2 has no System V IPC) | 5 | [posix-ipc-shm.md](posix-ipc-shm.md) |
| librt | Dynamic loading over PRX modules (`dlfcn.h`): `dlopen`, `dlsym` by name through the NID hash, `dlclose`, `dlerror` | 4 | [posix-dlfcn.md](posix-dlfcn.md) |
| libnet | POSIX network interfaces (`net/if.h`, `ifaddrs.h`, `sys/ioctl.h`): `getifaddrs`, `if_nameindex`, socket `ioctl` (`FIONBIO`, `FIONREAD`, `SIOCGIF*`), built on netctl | 11 | [posix-net-if.md](posix-net-if.md) |
