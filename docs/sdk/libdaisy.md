# Linking Daisy on the SPU

The SPU implementation is in the headers included by `<cell/daisy.h>`.
The SDK installs an empty `spu/lib/libdaisy.a` so existing link lines with
`-ldaisy` work unchanged. It defines no symbols. The SPU linker still reports
any missing definitions by name.

The PPU import archive `libdaisy_stub.a` is separate.
