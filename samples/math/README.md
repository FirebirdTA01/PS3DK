# math/

PPU maths validation samples.

| Sample | Validates | Status |
|---|---|---|
| `hello-ppu-libm-sysnames` | the system C maths library's remaining export names (the f4fast vector forms + underscore twins, the underscore accurate vector twins, the underscore scalar fast forms), supplied by our `libm_sysnames.a` and pulled in by `libm_stub.a`'s `GROUP(-lm_sysnames -lm)`; A2/A3 checked bit-exact against the API they wrap; prints a per-group count + `LIBMSYS_OK` |  |
