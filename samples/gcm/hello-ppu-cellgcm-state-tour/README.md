# cellGcm state tour

A self-checking tour over the native cellGcm state calls. Its 23 groups run 31
checks. The drawing tests use a 64x64 offscreen surface and read the pixels back
on the PPU. Each check prints one `PASS` or `FAIL` line, and the program returns
0 only when all of them pass.

## Running it in RPCS3

On a PS3 all 31 checks pass. RPCS3 does not pass all of them: with Write Color
Buffers off it fails most of the checks that read a drawn pixel back, and with it
on some checks still fail; which ones depends on the shader mode. Use a PS3 to
judge this sample.
