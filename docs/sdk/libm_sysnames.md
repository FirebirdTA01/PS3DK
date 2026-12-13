# libm_sysnames — system C maths library export names (PPU)

| Property | Value |
|---|---|
| Umbrella header | `<libm_sysnames.h>` |
| Archive | `libm_sysnames.a` (PPU ILP32 + LP64) |
| Pulled in by | `libm_stub.a` linker script `GROUP(-lm_sysnames -lm)` |
| Entry points | 102 (A1 21 + A1b 21 + A2 39 + A3 21) |
| Data models | ILP32 (`ppu/lib`) + LP64 (`ppu/lib/lp64`) |

## Why this archive exists

The platform ABI links its C maths from the PRX module `sys_libm`.  Our
toolchain answers that with the static newlib `libm` through `libm_stub.a`,
which is a linker script (`GROUP(-lm_sysnames -lm)`) rather than an import
library.  The system libm exports a set of C maths names that newlib `libm`
does **not** provide — the vector float4 "fast" forms and their underscore
twins, the underscore accurate vector twins, and the underscore scalar "fast"
forms.  Those names had no provider in our tree; `libm_sysnames.a` is it.

The name list is the authority: `docs/coverage.md`'s `libm_stub` missing list.
The archive defines exactly those names, with that spelling, and nothing more.

## Groups

| Group | Names | Source of the body |
|---|---|---|
| **A1** — vector float4 fast forms, un-underscored | 21: `acosf4fast asinf4fast atan2f4fast atanf4fast cbrtf4fast cosf4fast divf4fast exp2f4fast expf4fast expm1f4fast log10f4fast log1pf4fast log2f4fast logf4fast powf4fast recipf4fast rsqrtf4fast sincosf4fast sinf4fast sqrtf4fast tanf4fast` | out-of-line copies of our `<simdmath.h>` static inlines (the `__fm_` layer in `<simdmath/fastf4.h>` beneath them) |
| **A1b** — same, underscore twins | 21: `_<name>f4fast` | thin wrappers over A1 |
| **A2** — accurate vector float4, underscore | 39: `_<name>f4` (acosf4 asinf4 atan2f4 atanf4 cbrtf4 ceilf4 copysignf4 cosf4 divf4 exp2f4 expf4 expm1f4 fabsf4 fdimf4 floorf4 fmaf4 fmaxf4 fminf4 fmodf4 frexpf4 hypotf4 ilogbf4 ldexpf4 log10f4 log1pf4 log2f4 logbf4 logf4 modff4 negatef4 powf4 recipf4 remainderf4 rsqrtf4 sincosf4 sinf4 sqrtf4 tanf4 truncf4) | out-of-line definitions of the `_name` symbols the `<simdmath/_name.h>` inlines already provide; bit-exact with the API they wrap |
| **A3** — scalar fast forms, underscore | 21: `_f_<name>` (ceilf copysignf cosf exp2f expf fdimf floorf fmaf fmaxf fminf fmodf hypotf llrintf log10f log2f logf lrintf nearbyintf rintf sinf sqrtf) | call our accurate scalar libm functions (newlib `<math.h>`); a fast form only promises at most reduced accuracy, so the accurate result is valid |

## Accuracy

- **A1 / A1b**: the fast forms promise at most reduced accuracy.  `recipf4fast`,
  `rsqrtf4fast` and `divf4fast` are the hardware estimates (PPU `vrefp` /
  `vrsqrtefp`, with interpolation); `cbrtf4fast` is `cbrtf4`; the transcendental
  ones are the polynomial approximations in `<simdmath/fastf4.h>`.  The
  documented per-function domains and accuracies carry over unchanged, because
  the archive's bodies ARE those inlines.
- **A2**: bit-exact with the un-underscored accurate API each twin wraps
  (`_acosf4(x)` returns exactly `acosf4(x)`).
- **A3**: the accurate scalar result (newlib `libm`); a fast form only promises
  at most reduced accuracy, so this is always valid.  Faster bodies can follow
  with measurements.

## Clean room

The bodies are our own libsimdmath inlines and newlib's public `<math.h>`
functions, reached through the public interfaces.  Nothing is copied from any
other library.  The signatures come from the reference interface (the coverage
list, which is derived from it); no inline body from any private-mount header is
read.

## Tests

- `tests/sdk/libm-sysnames-test.sh` — (a) both archives define all 102 names
  with a per-group count; (b) a user TU that includes `<simdmath.h>` AND takes
  the address of each name links against `libm_stub.a` alone, in ILP32 and
  LP64; (c) mutation control: with the stub reverted to `INPUT(-lm)`, the link
  fails naming the symbol.
- `samples/math/hello-ppu-libm-sysnames` — calls every name once through a
  function pointer, checks A2/A3 bit-exact against the API they wrap, prints a
  per-group count and `LIBMSYS_OK` / `LIBMSYS_FAIL`, and exits by itself.
