# PSL1GHT/

| Sample | Validates | Status |
|---|---|---|
| `audiosync` | PSL1GHT port: `cellAudio` playback (`audioInit` / ring-buffer fill with a 48 kHz tone, `cellAudioAddData`) |  |
| `audiotest` | PSL1GHT port: query the current display resolution and play one audio block (`audioInit` / `audioPortOpen` / `playOneBlock`) through `cellAudio` |  |
| `blitting` | PSL1GHT port: `rsxSetTransferImage` blit of a source-bitmap region onto the framebuffer (with `rsxutil` render loop) |  |
| `gemsample` | PSL1GHT port: Eye + Move bring-up via libgem (`cameraInit` / `cellGemInit`); needs a PS3 Eye and a PS Move |  |
| `gemtest` | PSL1GHT port: libgem state machine (`cameraInit`, then `gemGetState` across the state transitions) |  |
| `kbtest` | PSL1GHT port: keyboard via `<io/kb.h>` (`ioKbInit` / `ioKbGetInfo` / `ioKbGetConfiguration` / `ioKbCnvRawCode` / `ioKbClearBuf` / `ioKbEnd`); ends on the Pad X button, optional netcat debug output |  |
| `padtest` | PSL1GHT port: `<io/pad.h>` + `<io/mouse.h>` input (`ioPadInit` / `ioPadGetInfo` / `ioPadGetData` / `ioPadSetActDirect` / `ioPadEnd`) |  |
| `debugtest` | PSL1GHT port: UDP send of debug lines to a host running `nc -l -u 18194` (netcat-style debug path for firmware where `ethdebug` is unavailable) |  |
| `echoserv` | PSL1GHT port: TCP/IP echo server (`<sys/socket.h>`; `bind` / `listen` / `accept` / `recv` / `send`) |  |
| `httptest` | PSL1GHT port: HTTP GET / SSL via `<http/https.h>` (`cellHttpResponseGetStatusCode`) after loading `NET` + `HTTP` sysmodules |  |
| `networktest` | PSL1GHT port: connect to a user-specified IP with both TCP and UDP and send a small message (`socket` / `connect` / `sendto` / `recvfrom`) |  |
| `spuchain` | PSL1GHT port: a chain of 6 SPU threads (each passes its result to the next), `spu_thread` + `mfc` round-trips per hop |  |
| `spudma` | PSL1GHT port: a PPU to SPU DMA round-trip (`mfc_put` in, `mfc_get` back, `mfc_write_tag_mask` wait-for-completion) |  |
| `spumars` | PSL1GHT port: MARS task loop (`mars/task.h` `mars_task_main`) with barrier signalling over `spu_printf` |  |
| `spuparallel` | PSL1GHT port: 6-SPU shared array (each SPU reads a slice via `mfc_get`, writes back via `mfc_put`; PPU verifies) |  |
| `spurs` | PSL1GHT port: 6-SPU Spurs bring-up (`<spurs/spurs.h>` `spursAttributeInitialize` / `spursGetSpuThreadId`) over `<lv2/spu.h>` |  |
| `sputest` | PSL1GHT port: minimal SPU image (`spu_writech(SPU_WrOutMbox, 0x1337BAAD)`) to confirm a SPU program executes |  |
| `sputhread` | PSL1GHT port: `spu_thread` mailbox round-trip (`spu_read_signal1` in, `spu_thread_send_event` out with x*3 / x*5) |  |
| `msgdialog` | PSL1GHT port: message dialog via `<sysutil/msg.h>` (`msgDialogOpen2` / `OpenErrorCode` / `Abort` / `Close`; pad + `rsxutil` render loop) |  |
| `osk` | PSL1GHT port: on-screen keyboard (`oskLoadAsync` / `oskAbort` / `oskSetInitialInputDevice` / `oskSetKeyLayoutOption` / `oskSetLayoutMode` / `oskUnloadAsync`; pad + `rsxutil` render loop) |  |
| `threadtest` | PSL1GHT port: `sysThread*` (LV2 thread surface) — `sysThreadCreate` / `sysThreadJoin` / `sysThreadYield` / `sysThreadGetStackInformation` / `sysThreadGetPriority` |  |

## Running in RPCS3

The `blitting` port 2D-blits into the colour buffer: `rsxSetTransferImage`
(`GCM_TRANSFER_LOCAL_TO_LOCAL`) copies a source-bitmap region onto the
framebuffer. Enable **Write Color Buffers** in RPCS3, or the emulator keeps
the clear only in its GPU copy of the frame and drops it when the 2D transfer
writes into the colour buffer, so the blit shows nothing or garbage (sheared /
smeared copy, trails; measured in t_b29e06bf). An emulator result is not a
hardware claim.
