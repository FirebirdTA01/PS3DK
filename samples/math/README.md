# math/

PPU maths validation samples.

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-libm-sysnames` | the system C maths library's remaining export names (the f4fast vector forms + underscore twins, the underscore accurate vector twins, the underscore scalar fast forms), supplied by our `libm_sysnames.a` and pulled in by `libm_stub.a`'s `GROUP(-lm_sysnames -lm)`; two TUs on purpose — `main.c` includes `<simdmath.h>` and computes the inline reference values, `extern_a1a2.c` declares the 60 A1/A2 names `extern` itself (no `<simdmath.h>` inline to shadow them) so the archive must supply them; every name checked bit-exact lane for lane; prints a per-group count + `LIBMSYS_OK` |  |
