# Known issues, limitations, and planned improvements

Running list of things the SDK currently works around, defers, or does
in a less-than-ideal way — each entry pairs the observed symptom with
the planned fix so we don't lose track of them when moving on to the
next surface.

---

## Small dbgfont text is hard to read at 720p

**Symptom:** text drawn with a scale below 1.0 on a 1280x720 display gets
fewer pixels than the 8x9 font has, so strokes merge or disappear.

**Workaround:** use scale 1.0 or more for small text, or a 1080p display
mode, where the same on-screen size has enough pixels.

**Planned fix:** a second, hand-drawn font for small scales.

---

## Kernel toolchain output is not fully functional on hardware

**Status:** open, cause not yet investigated.

**Symptom.** Binaries built with the kernel-side toolchain
(`powerpc64-ps3-kernel-elf`, built by
`scripts/build-ppu-kernel-toolchain.sh`, full 64-bit ABI) are not fully
functional: in a hardware report from the project director, a build of
lv2 made with it crashes on real devkit hardware.

**Scope.** This report concerns the kernel toolchain.  The application
toolchain (`powerpc64-ps3-elf`, ILP32 by default and `-mlp64`) is a
separate target; its behavior was not assessed by this report.

**Workaround.** No known workaround.  Do not rely on kernel-toolchain output running
correctly on hardware.

**Planned fix.** Reproduce the crash, compare the kernel toolchain's code
generation and link layout against a known-good build, and fix the
difference; then add a regression check for kernel-target output.

---

## C++ exceptions are not caught on the PPU in the default ILP32 ABI

**Status:** fixed on main (GCC patch 0037, now carried by 0059's DImode
Pmode with 0037 retired, and the matching CRT change);
affects v0.14.0 and earlier releases.

**Symptom (affected releases).** In the default ILP32 ABI, a C++ throw
never reaches its handler: the program prints `terminate called after
throwing an instance of '<type>'`, then `terminate called recursively`,
and aborts.  LP64 (`-mlp64`) is not affected.

**Cause.** The ILP32 unwinder treats the link register and the EH data
registers r3-r6 as 8-byte registers, but ILP32 code saved the link
register with a 4-byte store and reloaded r3-r6 with 4-byte loads.  The
saved link-register bytes and the resulting wrong return address were
measured on RPCS3 (v0.12.65 SDK probe).  The EH data register reload
mismatch was established from the disassembly; the register values on
handler entry were not captured.  The fix saves and restores the link
register and r3-r6 as 64-bit values.  The established toolchain also uses
a 64-bit link-register save.

**Workaround (affected releases).** Build code that needs C++ exceptions
for LP64: `-mlp64`, link against `$PS3DK/ppu/lib/lp64`, and run
`sprxlinker` on the ELF before `make_self`.  (Passing `--lp64` too is harmless
but a no-op: sprxlinker finds LP64 call sites from the stub shape, so the flag
is accepted for legacy scripts yet changes nothing — see the ABI spec §5.1.)

**Remaining limits.** Objects built with an affected toolchain still
save the link register in 4 bytes and cannot be unwound through; rebuild
any C++ library that exceptions must pass through.  Exceptions cannot
propagate across PRX/import calls: firmware PRX frames have no unwind
information.

---

## PPU C++ runtime is built for a single-threaded model

**Status:** fixed in v0.26.0.  The PPU GCC 16 toolchain builds libstdc++
and libgcc with the POSIX thread model over librt's pthreads, so
`std::thread`, `std::mutex`, `std::condition_variable` and `std::future`
work, function-local statics are initialised under a guard and
`std::shared_ptr` counts are atomic.  Objects built by an older toolchain
must be rebuilt to get these.  Documented here for the history.

**History.** Up to v0.14.0, libsupc++ kept its exception globals (the
caught-exception stack and uncaught count behind
`std::current_exception()` and `std::uncaught_exceptions()`) in one
object shared by every PPU thread; GCC patch 0038 made them thread-local.
Until v0.26.0 the PPU GCC was configured with `--enable-threads=single`:
`std::thread` could not launch, `std::mutex` was missing, `shared_ptr`
counts were not atomic and function-local static initialisation was not
guarded.

---

## NP SNS and Commerce2: corrected IDs load in RPCS3

**Status:** the header's former `CELL_SYSMODULE_SNS` value `0xf043` was
incorrect. It now aliases `CELL_SYSMODULE_SYSUTIL_NP_SNS`, value `0x0059`.
The earlier RPCS3 LLE result, `CELL_SYSMODULE_ERROR_UNKNOWN` (`0x80012002`),
was measured using the wrong ID. It does not establish that the SNS module
was retired or that firmware rejects the corrected ID.

The related Commerce2 alias is also corrected: `0x003e` belongs to
`CELL_SYSMODULE_SYSUTIL_GAME`; NP Commerce2 is `0x0044`.

**Measured validation (2026-09-27).** The corrected SNS and Commerce2
samples both returned `0x00000000` from their module-load calls in RPCS3,
then exited normally. The sample sources, SELF files, emulator and
configuration were pinned for these runs. This establishes module loading
on that tested emulator configuration; online services and physical
hardware remain unverified. The earlier wrong-ID result is retained as
historical evidence, not as a firmware-retirement diagnosis.

---

## Compact `.opd` emission: achieved (retired from issues list)

**Status:** complete.  GCC `-mps3-opd-compact` flag emits native 8-byte
`.opd` entries; the TOC word (offset +4) is `R_PPC64_ADDR32 against .TOC.`
(GCC 0007 emits `.long .TOC.`) and binutils writes the module TOC base into
offset +4 at link time. No relocation 107 appears in PS3DK `.opd`. The transitional 24-byte-with-
compat-packing form (GCC stock backend + sprx-linker post-link) has been
retired; all call sites now use the native 2-word read sequence.

**Validation.** See `docs/abi/compact-opd-migration.md` for conformance
notes and test plan. The ABI spec (`docs/abi/cellos-lv2-abi-spec.md`)
and architecture overview (`docs/abi/toolchain-architecture.md`) have
been updated to reflect the achieved state.

---

## FIFO wrap drain-wait causes occasional frame flicker

**Status:** the claim below that the single-buffer wrap "works correctly"
was WRONG, and is corrected here rather than rewritten.  The one-phase wrap
(JUMP at the tail, `PUT = begin`, wait `GET == begin`) LOSES A WHOLE LAP when
the application has not flushed since the previous wrap: `PUT` and `GET` both
sit at begin, `GET == begin` is already true (it is the idle state), the wait
returns at once and the lap is overwritten unexecuted.  It also loses a
flushed lap the GPU has not started fetching.  Found by the EMP team
(2026-09-24, E5 log); fixed by the two-phase wrap in
`sdk/libgcm_cmd/src/ps3tc_fifo_wrap_protocol.h` (t_38e8bf5a), guarded by
`tests/sdk/fifo-wrap-protocol-test.sh`.  Whether the "flicker" below was
this command loss rather than drain time has NOT been verified.

**Symptom.** All ported samples that exercise the FIFO wrap path
(`spinning-cube`, the textured-quad port, every other
cellGcm-driven render with CB_SIZE around 64 KB) run indefinitely
with our native wrap callback, but exhibit an occasional mild
flicker — one dropped frame each time the command FIFO wraps. In
practice this lands roughly every ~1.25 s at 60 fps with the
sample's default `CB_SIZE = 0x10000` (64 KB) and ~800 FIFO bytes
per frame.  The failure mode is SDK-wide, not sample-specific:
any draw-loop that issues enough FIFO commands to wrap the ring
triggers the drain-wait spin.

**Where it is.** `sdk/libgcm_cmd/src/ps3tc_fifo_wrap.c` —
`ps3tc_fifo_wrap_callback`. It's a single-buffer in-place wrap.  As
first written it wrote the JUMP-to-begin command, set
`ctrl->put = begin_off`, then spun on `ctrl->get != begin_off` via
`sys_timer_usleep(30)` until the GPU followed the JUMP (see the Status
correction: that loses unpublished laps).  It now publishes the lap to the
JUMP and waits for GET there first, then releases the JUMP. That spin **is the drain** — PPU is
blocked until the GPU has processed every command ahead of it. If
the wait lands mid-frame, the frame's budget blows past VSYNC and
you see a visible stutter.

**Four async-wrap attempts, all reverted.** We've tried to replace
the drain-wait with double-buffered back-end-label sync three
times.  Each attempt failed differently and each failure pointed
at a real constraint the final design has to satisfy:

1. **PUT set past the JUMP** — first attempt advanced PUT to a
   point inside the target half (so the GPU would follow the JUMP
   and keep consuming into new commands).  Symptom: cube rendered
   correctly at first, then entered a visible "rotation loop" —
   cube rotated forward, skipped backward, rotated forward again.
   Cause: PUT pointed into memory the PPU hadn't rewritten yet;
   GPU re-consumed whatever commands happened to still be sitting
   in the target half from the previous pass.  Fix direction: PUT
   after wrap must sit exactly at the JUMP target (where GET will
   catch up and idle), never past it.

2. **No PUT advance at wrap** — second attempt emitted the label
   + JUMP into ctx but left PUT untouched, assuming the next
   app-side `cellGcmFlush` would cover both the JUMP and the new
   commands in one bump.  Symptom: hard freeze before the first
   rendered frame.  Cause: by the time ctx->current advanced past
   the JUMP the wrap callback had already returned; the firmware
   at that point expected PUT to be coherent with ctx->current on
   the next flush, but our JUMP was "behind" PUT in ring order,
   so the GPU never saw it.  Fix direction: PUT has to move at
   the wrap itself, not be deferred to the caller.

3. **PUT = target_off, label-poll wait** — third attempt (closest
   to the design above).  Emit label-write + JUMP at ctx->current
   in the exiting half, set PUT = target_off (the entering
   half's begin), then poll the entering half's "I'm-done" label.
   Symptom: rendered ~17 frames, then froze mid-run; PPU still
   live (PS button worked), GPU stopped advancing GET.

4. **Retest of #3 with verified clean build/install** — after
   diagnosing that earlier "fix" tests had been contaminated by
   stale archives in `$PS3DEV/psl1ght/ppu/lib/` (the sample was
   linking against a not-yet-installed change), iteration 3 was
   rebuilt with explicit `make install` + symbol verification
   in the ELF (`g_half_a_begin` etc. present) and re-tested.
   Same freeze at the same ~17 frame mark.  This confirms the
   failure is a real design bug, not a build artefact.  Most
   likely causes, in priority order:

   - **~~Semaphore byte-swap mismatch.~~** Ruled out.  RPCS3's
     `nv4097::back_end_write_semaphore_release`
     (`rpcs3/Emu/RSX/NV47/HW/nv4097.cpp`) applies the exact same
     self-inverse permutation PSL1GHT emits:
     `val = (arg & 0xff00ff00) | ((arg & 0xff) << 16) | ((arg >> 16) & 0xff);`
     The two swaps cancel, so polling for the raw ticker is the
     correct shape.  Texture-read release writes `arg` verbatim
     — if we ever want a non-swapping path (easier to reason
     about) we can use `SEMAPHORE_TEXTUREREAD_RELEASE` instead,
     but the swap itself is not the bug.
   - **Label slot collision.**  We picked slots 253/254 on the
     reasoning that retail-app labels stay in 0..127, but the sample's
     `cellGcmFinish(n)` path and PSL1GHT's flip machinery both
     use labels in higher ranges.  If either touches 253/254
     the value flips under us.  A safer choice is to query
     `cellGcmGetLabelAddress` at install time, remember the two
     pointers, and reset them only through those pointers.
   - **GPU stops before reaching the label-write.**  Our label
     emit sits just before the JUMP, so if the GPU halts on an
     earlier command in the half (e.g. the surface setup in
     frame 0 triggers a state we don't handle) the label never
     fires and we wait forever.  The right mitigation is a
     bounded wait (fall back to drain-wait on timeout) — but
     that shouldn't be the first-line design, just a
     belt-and-suspenders backstop.

   - **First-wrap JUMP lands in unwritten half-B memory.**
     Most likely theory after ruling out the swap.  Our
     `ps3tc_fifo_wrap_install` shrinks `ctx->end` to half-A's
     limit but doesn't prime half-B with a valid "idle" command
     stream.  On the first wrap we point PUT at B_begin; GPU
     follows our JUMP there and finds `GET == PUT`, so it idles
     correctly *that time*.  But the firmware's preamble in
     half A may have included commands whose processing
     extends past what we think "A_end" means, and if GPU
     ends up reading any unwritten byte in B's reserve area
     as a method-0 command with a non-zero arg count, it can
     stall waiting for data that never comes.  Fix direction:
     pre-write a safe placeholder (JUMP-back-to-self or a
     single RETURN/NOP pair) at every half's reserve area at
     install time, so any stray read lands on a well-defined
     no-op.

**What the correct fix needs.**  In order:

1. Confirm on RPCS3 exactly how `NV4097_SET_SEMAPHORE_RELEASE`
   writes the value — swapped or un-swapped — so the PPU-side
   poll compare is the right shape.  Same check for real PS3 if
   we get hardware access later.
2. Reserve label slots through `cellGcmSetDefaultCommandBuffer` /
   `cellGcmGetLabelAddress` rather than hard-coding 253/254, and
   make sure nothing else in our stack (sysutil, flip path,
   dbgfont tier-2) touches the same slots.
3. Keep the single-buffer drain-wait as the fallback — not
   removed from the file, just behind a compile-time switch —
   so a broken async path can be reverted without a rebuild of
   the whole SDK.
4. Test against spinning-cube (tight wraps, small CB), flip_immediate
   (larger CB, flip-synced), and our own triangle sample
   simultaneously before declaring it fixed.  The failure modes
   so far have all been "works for N frames then desyncs", so
   a short validation run is not sufficient.

**Why we're not doing it right now.** Three iterations without
progress indicates the issue is in our understanding of how
SEMAPHORE_BACKENDWRITE_RELEASE lands on RPCS3 / real hardware,
not in the callback glue.  Resolving that is more about reading
the RPCS3 source / NV40 docs than writing more code.  The
current single-buffer-with-drain-wait version is correct under
all observed workloads; it just flickers on each ~1.25 s wrap.
We revisit when either the flicker blocks a sample we care
about, or we have independent verification of the semaphore
encoding on both targets.

---

## <cell/dbgfont.h> on-screen renderer — per-glyph rotation pending

**Status:** tier-2 shipped.  `sdk/libdbgfont/libdbgfont.a` draws real
text over the frame via NV40 through the native `cellGcm*` surface
(128×128 alpha atlas, passthrough VP + alpha-kill FP compiled by
rsx-cg-compiler, 8-bit unit remapped to RGBA, QUADS draws).  Header is now
pure declarations; samples link `-ldbgfont`.  Verified in
`samples/gcm/hello-ppu-dbgfont` with rainbow / pulse / rigid-word-
spin animations.

**Enhancement — `cellDbgFontPutsRotated`.**  The current Printf/Puts
API emits axis-aligned quads, so callers can rotate where a *word*
sits on screen (reposition each letter along a rotating direction
vector — what the dbgfont sample's SPIN line does) but cannot tilt
the *glyphs themselves*.  The natural extension is a new entry:

```c
int32_t cellDbgFontPutsRotated(float x, float y, float scale,
                               float angle_rad,
                               uint32_t color, const char *s);
```

Implementation shape (in `sdk/libdbgfont/src/dbgfont.c`):

1. Compute `cosθ, sinθ` once per call.
2. For each glyph, compute the four quad corners relative to the
   glyph's local pivot, rotate each by `(cosθ, sinθ)`, then add the
   glyph's anchor point in screen NDC.  The quad becomes a rotated
   parallelogram instead of an axis-aligned rectangle — same UV
   assignments as today, different positions.
3. Advance the horizontal layout cursor in the word's local frame
   (rotated basis), so successive glyphs stay neighbours even when
   the whole string is tilted.
4. Factor `append_glyph` so Puts (no rotation) and PutsRotated share
   the UV / color / pool-push bookkeeping — only the four positions
   differ.

No shader changes needed — the rotation happens on CPU in the vertex
write-out, and the existing passthrough VP carries the already-rotated
positions straight to NDC.  Aspect-ratio correction for non-square
screens is the caller's responsibility (same as the word-rotation
pattern in the sample) unless we want to bake in a screen-aspect
uniform; keeping it explicit keeps the API orthogonal.

Follow-up after this: add `cellDbgFontPrintfRotated` (va_list form)
and optionally a pivot-offset variant for rotating around a glyph-
local anchor other than the baseline.

---

## SPRX stub trampolines: frame-less, no SP shift

**Status:** fixed 2026-04-27 in `tools/nidgen/src/stubgen.rs` with a
frame-less wrapping shape.  Superseded: `sprxlinker` now rewrites the
post-`bl` `nop` to the TOC restore for every call to a tail-call stub, so
both ILP32 and LP64 stubs use the frame-less `bctr` tail-call form (see
"Current shape" below).  The history below is kept because the
frame-less rule is load-bearing and easy to regress.

**Symptom.** With a `bctr` tail-call leaf trampoline (the system
SDK's stub shape, byte-identical to `libspurs_stub.a`), every SPRX call
that touches the TOC after returning crashes — `r2` is left holding the
SPRX's TOC instead of the caller's.  With an `stdu`-allocated wrapping
trampoline (our original shape), every SPRX function with **>8
arguments** (the spillover lives at `caller_sp+112+`) returns
`CELL_*_ERROR_INVAL` because the SP shift moves the parameter-save area
out from under the SPRX's argument loads.  The canonical reproducer is
`cellSpursJobChainAttributeInitialize` (14 args, 6 spilled).

**Why the system shape doesn't work in our toolchain.**
The system's `bctr` tail-call assumes the caller's compiler emits
`ld r2, 40(r1)` immediately after every `bl __<name>` to restore TOC
across a cross-module call.  The established compiler does this; our
PPU GCC + PSL1GHT linker treats the stub archive as intra-DSO (because
it's statically linked into the same binary) and leaves the trailing
`nop` un-rewritten.  Without the caller-side restore, `r2` holds the
SPRX TOC after return and the next TOC-relative load reads garbage.

**Why `stdu`-frame wrapping doesn't work either.**
A wrapping trampoline (`stdu r1,-N(r1); ...; bctrl; addi r1,r1,N; ...; blr`)
fixes `r2` (it's restored before `blr`) but shifts SP across the
`bctrl`.  The SPRX prologue does its own `stdu r1,-frame(r1)` and
accesses caller-passed stack args at `NEW_r1 + frame + 112`, expecting
that to equal the original `caller_sp + 112`.  Our extra frame shifts
that by `N` so the SPRX reads garbage from the wrong offsets.

**Former working shape — frame-less wrapping.**
```asm
mflr   0
std    0, 24(1)        ; save caller LR in caller-frame scratch slot
std    2, 40(1)        ; save caller TOC in standard slot
lis    12, slot@ha
lwz    12, slot@l(12)
lwz    0, 0(12)        ; SPRX entry EA
lwz    2, 4(12)        ; SPRX TOC
mtctr  0
bctrl                  ; call SPRX (LR clobbered, comes back here)
ld     2, 40(1)        ; restore caller TOC
ld     0, 24(1)        ; restore caller LR
mtlr   0
blr
```

**Current shape — frame-less tail call (ILP32 shown; LP64 saves with `std`).**
```asm
stw    2, 40(1)        ; save caller TOC word in standard slot
lis    12, slot@ha
lwz    12, slot@l(12)
lwz    0, 0(12)        ; SPRX entry EA
lwz    2, 4(12)        ; SPRX TOC
mtctr  0
bctr                   ; tail-call SPRX; it returns straight to the caller
```

`sprxlinker` finds every `bl` to a stub of this shape and rewrites the
`nop` after it to the matching restore (`lwz r2,40(r1)` after a `stw`
stub, `ld r2,40(r1)` after a `std` stub), which supplies the caller-side
TOC restore the wrapping shape used to do itself.  It refuses a call to
such a stub that is followed by anything other than a `nop` or an
existing restore of the matching width.

Key invariants — break any of them and one class of caller starts
crashing again:

- **No `stwu`/`stdu`.**  SP unchanged across the dispatch so the SPRX
  finds caller-passed stack args at `caller_sp+112+`.
- **`r2` save at `sp+40` at the data model's width.**  ILP32 must use
  `stw`: the ILP32 indirect-call sequence saves and reloads r2 there as
  a 4-byte word and `sprxlinker` cannot rewrite indirect calls, so an
  8-byte `std` would leave the zero high word at `sp+40` and a caller
  that reached the import through a function pointer would reload
  r2 = 0.  LP64 uses `std`.
- **The post-`bl` `nop` must reach `sprxlinker`.**  Without the rewrite,
  `r2` holds the SPRX TOC after return.

**How to validate after touching the stub generator.** Rebuild a sample
that exercises a >8-arg SPRX function and run it on RPCS3.
`samples/spurs/hello-ppu-spurs-job-chain` is the canonical regression
test — its `cellSpursJobChainAttributeInitialize` call has 14 args and
won't return success unless the invariants above hold.

---

## Struct pointer fields crossing Cell SPRX boundary need ATTRIBUTE_PRXPTR

**Status:** operational note. Applies to every new `cell/*.h` struct
whose memory layout is consumed by a runtime-loaded Cell SPRX
(cellJpgDec, cellAudio, cellPngDec, etc).

The platform ABI compiles with a 32-bit-pointer ABI globally; every
Cell SPRX expects "4-byte pointer at offset X" from the caller's
struct. Our PPU64 toolchain uses natural 8-byte pointers, so a plain
`void *field;` occupies 8 bytes and shifts every downstream field by
4 (plus alignment padding). The SPRX reads offsets that no longer
match and dereferences junk.

**Fix:** every pointer field (including function pointers) in a
struct that the SPRX reads must be tagged `ATTRIBUTE_PRXPTR` (expands
to `__attribute__((mode(SI)))`). Include `<ppu-types.h>` for the
macro. Pure-output structs the caller only reads (CellXxxInfo,
CellXxxOutParam returned from ReadHeader / SetParameter) don't need
it unless they chain into a later SPRX call.

**Symptom:** crash inside the SPRX reading an address shaped like
`0x00000000XX000000` or `0x0000000XXX00000000` (32-bit value landing
in the high half of a 64-bit read). Runs fine up to the first SPRX
call that consumes the malformed struct. Discovered on jpg_dec port
(2026-04-24), applied to `sdk/include/cell/codec/jpgdec.h` for
`CellJpgDecThreadInParam` / `CellJpgDecSrc` / `CellJpgDecInParam`.

Handle types warrant the related pattern: when the system header
declares a handle as `void *`, prefer `typedef uint32_t CellXxxHandle;`
in ours. The SPRX writes 4 bytes into `*handlePtr` at Create; a
`uint64_t` or `void *` destination leaves the low 4 bytes undefined
and handle-roundtrip fails with `CELL_XXX_ERROR_ARG`. Pattern already
in pngdec and jpgdec handles.

---

## Cell OS-compat struct-field aliases live in SDK, not in PSL1GHT

**Status:** fixed. Documented here for the history of how it
evolved, because the patches/psl1ght/ tree still carries two
retired patches (0025, 0026) that describe the original PSL1GHT
edits before the fix moved over.

PSL1GHT's struct fields use camelCase (`antiAlias`,
`resolution`); the platform ABI sample code writes them lower (`antialias`,
`resolutionId`). The PSL1GHT patches added anonymous unions so
both names resolve to the same u8; we've since moved that aliasing
into our own SDK structs (`CellGcmSurface`, `CellVideoOut*`) so
PSL1GHT's tree stays unmodified.

---

## cellGcmSetTimeStamp was emitting invalid FIFO words via PSL1GHT

**Status:** fixed.

PSL1GHT's `rsxSetTimeStamp` (in `librsx/commands_impl.h`) reserves
2 FIFO slots but writes to slot `[2]` instead of `[1]`, leaking
past the reservation and leaving the arg word uninitialized. On
RPCS3 that surfaces as `NV4097_GET_REPORT: Bad type 0` spam every
frame and, over thousands of frames, accumulates into enough FIFO
corruption that the `spinning-cube` sample visibly stops rendering
without crashing. Replaced by a native emitter in
`sdk/include/cell/gcm/gcm_command_c.h::cellGcmSetTimeStamp` that
uses our own `ps3tc_gcm_reserve` helper — arg encoding matches the
canonical `offset | (type << 24)` from the system the platform ABI's
`gcm_methods.h`.

---

## FIFO-wrap callback ABI had a latent register-clobber bug

**Status:** fixed.

The inline asm trampoline used to invoke the firmware-registered
FIFO-wrap callback (`ps3tc_gcm_invoke_callback` in
`sdk/include/cell/gcm/gcm_cg_bridge.h`, mirrored in PSL1GHT's
`rsx_function_macros.h`) relied on GCC coincidentally keeping the
`ctx` and `count` function arguments in r3/r4 across the asm
block. The asm never explicitly moved them into the ABI-required
registers and never clobbered r3/r4/caller-saved regs. Adding any
code before the asm (e.g. a printf, a counter increment) shuffles
GCC's register allocation enough to call the firmware callback
with garbage in r3 — at which point the firmware dereferences
`ctx->current` through garbage and segfaults.

Our version now does explicit `mr 3, %1` / `mr 4, %2` inside the
asm and lists r3/r4/r5…r12/cr0/cr1/lr/ctr/memory in the clobber
list, so it's robust to any arrangement of code before the asm.
PSL1GHT's mirror still has the original form — it only works
because the function has no body before the asm. Any user who
copies the pattern and adds code breaks it.

---

## Firmware FIFO-wrap callback deadlocks on RPCS3 after ~140 frames

**Status:** fixed.

The default wrap callback `cellGcmInit` installs via
`gcmInitBodyEx` writes the JUMP command back to `begin` but never
advances the PUT register, so the GPU never sees the JUMP, and
the callback spins waiting for GET to wrap forever. The sample
shows up as "cube stops rendering at ~frame 145" with no error
in the RPCS3 log. Documented in
`sdk/libgcm_cmd/src/ps3tc_fifo_wrap.c`. Our native callback
(`ps3tc_fifo_wrap_install`) takes over `ctx->callback` right
after `cellGcmInit` to dodge this entirely.

---

## PSGL runtime — shipped with known stubbed sub-surfaces

**Status:** shipped. Core PSGL, GLU, and SPU drawing acceleration are
shipped; 21 samples build against it. Selected sub-surfaces (CgFX
effects framework, runtime Cg compiler, program combination, and
hardware cursor) remain stubbed.

The SDK ships the OpenGL-ES-flavoured PSGL runtime sitting on top of GCM:
- **PPU libraries and headers:** `ppu/lib/libPSGL.a` (and `lp64/libPSGL.a`),
  `ppu/lib/libPSGLU.a`, `<PSGL/psgl.h>`, and `<PSGL/psglu.h>`.
- **SPU libraries and tools:** `spu/lib/libspuPSGL.a`, `<PSGL/spu_psgl.h>`
  (installed at `spu/include/PSGL/spu_psgl.h`), `tools/psgl`, and
  `spu-elf-to-ppu-obj.exe` (as recorded in `CHANGELOG.md`).
- **Sample suite:** 21 samples under `samples/toolchain/`
  (`hello-psgl-*` and `hello-psglu`) build against it, covering basic
  clear, textured and rotating quads, fixed-function pipeline, VBOs, MSAA,
  blend, fog, lighting, shaders, and SPU draw pipelines.

**Stubbed / unimplemented sub-surfaces:**

1. **`libPSGLFX.a` (empty archive placeholder):** `ppu/lib/libPSGLFX.a`
   is an 8-byte empty archive (`!<arch>\n` produced by
   `sdk/libPSGLFX_stub/Makefile`) provided as a build-unblock placeholder
   to satisfy linker flags (`-lPSGLFX`) in samples and templates. The
   CgFX Effects Framework runtime (`cgCreateEffect`, `cgCreateTechnique`,
   etc.) is not implemented.
2. **Runtime Cg compiler (`sceCgc*`):** `sceCgcNewContext` (and related
   functions in `sdk/libPSGL/src/cgc_compiler.c`) returns `NULL`. PSGL
   requires precompiled shader binaries or bytecode; on-device string
   compilation via `sceCgc` is not functional.
3. **Cg program combination:** `cgCombinePrograms`, `cgCombinePrograms2`,
   and `cgCombinePrograms3` (in `sdk/libPSGL/src/cg_runtime.c:1002-1010`)
   return `NULL`.
4. **Hardware cursor:** Hardware cursor control functions in
   `sdk/libPSGL/src/psgl_bootstrap.c:402-435` (`psglInitCursor`,
   `psglSetCursorEnable`, `psglSetCursorDisable`,
   `psglSetCursorImageOffset`, `psglSetCursorPosition`,
   `psglUpdateCursor`) unconditionally return
   `PSGL_HW_CURSOR_ERROR_FAILURE` (`-1`).

---

## A misaligned float or double load silently kills the PPU thread on hardware

**Status:** fixed in the compiler in v0.22.0 for accesses it can see are
under-aligned; a misaligned `float *` / `double *` is still undefined
behaviour and still faults.

**Symptom.**  On a real PS3, a floating-point load from an address that is
not 4-byte aligned (`lfs` at an address that is 2 mod 4, for example) ends
the PPU thread that executes it.  There is no crash report and no message.
The rest of the process keeps running, and `sysThreadGetPriority` on the
dead thread returns `ESRCH` (`0x80010005`).  RPCS3 does not model the
fault, so the same program runs correctly there.  The lv2dbg PPU exception
handler is refused on retail firmware (`0x8001042c`), so it cannot report
the fault either.

The PPU compiler emits such loads in two common shapes:
- `float f; memcpy(&f, p, 4);` from a pointer of unknown alignment, at -O2,
  compiles to a single `lfs` from `p`;
- a `float` or `double` member of a packed struct (`#pragma pack(1)`,
  `__attribute__((packed))`) at a misaligned offset can compile to a plain
  `lfs` / `lfd` from the misaligned address, even at -O0.

Reading binary file formats is the usual way to hit it.

**Workaround.**  Compile with `-mstrict-align`, or read floating-point
fields from byte buffers as integers (assemble a `uint32_t` from the four
bytes, then copy it into a `float` local).  To detect a worker that died,
check `sysThreadGetPriority(tid, &prio)` for `ESRCH`.

**Fix.**  The compiler no longer emits floating-point loads or stores
through memory it cannot prove aligned (the memcpy and packed-member shapes
above); those values travel through integer registers instead.  It cannot
help when a `float *` or `double *` itself holds a misaligned address, for
example a byte buffer cast to `float *`: C assumes the pointer is aligned.
Copy such fields out with `memcpy`.

---

## An 8-byte store the compiler makes into RSX memory stops the program on hardware

**Status:** fixed in the compiler (GCC patch 0105, `-mdword-access=word`, the
default).  Programs built with an earlier release need a rebuild.

**Symptom.**  On a real PS3, a program that fills a vertex buffer in RSX
local memory stops at the line that writes it: nothing is drawn, and the
process has to be ended from outside.  RPCS3 does not model the fault, so
the same program draws there.

The cause is an 8-byte integer store (`std`) or load (`ld`) at an address
that is not a multiple of 8, into that memory.  The source has no such
access; the compiler made it from narrower ones:
- assigning a struct of floats, 28 bytes with 4-byte alignment, into an
  array compiled at -O2 to `std` at offsets 28, 36 and 44;
- `memcpy` and `memset` of a small constant size, also through `void *`
  and `char *`, compiled to `ld` and `std` at any address;
- neighbouring 4-byte stores were joined into one `std`.

**Workaround for an earlier release.**  Compile the files that write to RSX
memory with `-mstrict-align`.

**Fix.**  With `-mdword-access=word` the compiler makes an 8-byte integer
load or store by itself only where it knows the address to be aligned to
8 bytes.  Everywhere else a copy, a clear, a `memcpy` or `memset` of constant
size and joined accesses use at most 4 bytes at a time.  An access the
source makes with an 8-byte type of full alignment (a `double`, a 64-bit
integer, a struct aligned to 8 bytes) is unchanged, and so are saved
registers, spills and arguments.  A 64-bit integer or a `double` that the
source places below 8-byte alignment is read and written in smaller pieces,
like a copy: a member of a packed struct or of a struct under
`#pragma pack(4)`, a type declared with `aligned(4)`, each part of a
`_Complex double`.  Measured between two builds of the whole package that differ only by this
change, the SDK libraries have 1.4 % more instructions (1.9 % in the LP64
libraries), the compiler's own libraries 0.3 %, and the port libraries
0.5 %; newlib and all SPU code are identical.  The samples grow by about
2 %.

**What it costs in time, measured on a PS3.**  One program holds the same 18
small loops three times: compiled with `-mdword-access=word`, with
`-mdword-access=any`, and by a compiler that does not have the rule.  Every
loop is timed at eight stack positions and the results of the three copies
are compared (all equal).  The two copies without the rule agree within
0.5 % in every loop but two (float vector 0.9 %, draw calls 2 %).  Time with
`word` divided by time with `any`:

| Loop | `word` / `any` |
|---|---|
| LZO1X decompressor | 1.06 |
| inflate | 1.06 |
| LZMA decompressor | 1.02 |
| struct of floats assigned in a loop, 12 bytes | 1.05 |
| the same, 20 bytes | 1.18 |
| the same, 28 bytes | 1.58 |
| the same, 36 bytes | 1.45 |
| `memcpy` of 8 bytes through `void *` | 0.90 |
| the same, 12 bytes | 1.04 |
| the same, 16 bytes | 0.99 |
| the same, 28 bytes | 1.59 |
| the same, 32 bytes | 1.51 |
| the same, 64 bytes | 1.37 |
| 64-bit hash read from bytes | 0.97 |
| command buffer writer | 1.00 |
| float vector and matrix loops | 1.00, 0.99 |
| draw call sequence through the SDK's command functions | 0.85 |

So a loop that does nothing but copy 20 bytes or more through places of
4-byte alignment is up to 59 % slower: the copy has twice the loads and
stores (14 against 8 for 28 bytes).  The decompressors are 2 to 6 % slower.
The draw call sequence is 15 % faster and the 8-byte `memcpy` 10 % faster
with the rule; the cause of these two was not examined.  A program that
mixes such copies with other work sees a correspondingly smaller part of
these numbers.

**When to use `-mdword-access=any`.**  It gives the earlier code back for
one file: 8-byte accesses at any address.  Use it only for a file whose data
never lies in RSX memory and whose inner loop copies short runs of bytes
through `char` or `void` pointers, such as a decompressor, or assigns structs
of 20 bytes or more that have 4-byte alignment, when a measurement shows that
the file is slower without it (the table above gives the size of the effect
on a PS3).  Do not use it for
code that writes vertices, textures or commands.  It cannot help when the
source itself stores a 64-bit value through a misaligned pointer: write
such a value in two 4-byte halves.

---

## A small struct passed by value can be used whole as an address

**Status:** fixed in v0.23.0: the compiler forms every address from a zero-extended
32-bit pointer (GCC patch 0059).  The check below still ships with the SDK
for binaries built by an older release.

**Symptom.**  In the default PPU ABI (32-bit pointers in 64-bit registers),
a struct of 8 bytes or less passed by value, such as `std::string_view`,
arrives packed in one register: one member in the high 32 bits, the other in
the low 32.  The compiler extracts both members correctly, but it can also
use a plain copy of the whole register as a pointer, for example to start a
loop over the characters.  The address then has the other member in its
upper 32 bits (`0x9_4170d038` for a 9-character string at `0x4170d038`).
On a PS3 the load faults and the thread stops.  RPCS3's default PPU
recompiler either truncates the address and runs on or crashes; its PPU
interpreter stops with `Narrowing error (object: 0x...)`.

**Workaround.**  On the PS3 path, pass such structs by const reference
(`const std::string_view&`), not by value.  To find affected functions in a
build, run the check that ships in `bin/`:

    python bin/ppu-packed-arg-scan.py <your.elf>

It exits 1 and lists each function that addresses memory through a packed
argument register.  A clean result is not a proof: it only sees functions
that read the register's high half with a 32-bit shift.  For a definitive
run, boot in RPCS3 with `PPU Decoder: Interpreter (static)`.

**Fix.**  Since v0.23.0 the compiler zero-extends 32-bit pointers wherever
they are used as addresses; rebuild with v0.23.0 or later.

---

## POSIX file sizes are 32-bit in the default PPU ABI

**Status:** documented limitation; see `docs/abi/large-file-off-t.md`.

**Symptom.**  In the default PPU ABI (ILP32), `off_t` is a signed 32-bit
`long`, so `stat()` / `fstat()` return a 32-bit `st_size`.
Before v0.19.0 `runtime/lv2/librt/fstat.c` copied LV2's 64-bit size into it
without a check, so a file of 2 GiB or more reported a negative or truncated
`st_size`.  Since v0.19.0 `stat()` / `fstat()` (and `stat64()` / `fstat64()`,
which take the same `struct stat`) fail with `-1` and `errno = EOVERFLOW` for
such a file, as POSIX requires.  The LP64 multilib (`-mlp64`) has a 64-bit `off_t` and is not
affected.

**Workaround.**  For sizes, use `cellFsStat` / `cellFsFstat` (`st_size` is
`uint64_t`); for offsets, use `lseek64` (`_off64_t`), not `lseek`.

**Not planned.**  `off_t` itself stays 32-bit: widening it is a libc ABI break for every archive
and portlib built against it.

---

## Shader compiler accepts tex2D with derivatives in a vertex shader

**Status:** open. The call compiles with a warning; the next minor release
refuses it.

A vertex texture fetch has an explicit level and no derivatives. The
established compiler refuses `tex2D(s, uv, dx, dy)` in a vertex shader with
C1115. This compiler accepts it, reads level 0 and ignores `dx` and `dy`.

**What to do now:** call `tex2Dlod(s, float4(uv, 0, level))`, or
`tex2D(s, uv)` for level 0. Fragment shaders use the derivatives.

---

## Shader compiler refuses normalize, reflect and refract of scalars

**Status:** open, in fragment and vertex shaders. The call is an error; no
shader gets a wrong value from it.

`normalize`, `reflect` and `refract` have vector versions only. Given scalars,
the established compiler takes one of the vector versions; this compiler
reports an ambiguous overloaded function:

```cg
float4 main(float4 t : TEXCOORD0) : COLOR
{
    half h = t.x;
    fixed4 x = t;
    return (refract(x.x, x.y, h)).xxxx; // refused here, accepted there
}
```

The same holds for `normalize(s)`, and for `reflect(a, b)` unless both
arguments are `half` or `fixed`: that call is ambiguous in both compilers.

**What to do now:** give the function vectors. The vector version a scalar call
takes is easy to misjudge, so write the width you mean, for example
`refract(float3(i), float3(n), eta)`.

---

## Shader compiler accepts out and inout arguments of another type

**Status:** open. The call compiles with a warning; the next minor release
refuses it.

An `out` or `inout` parameter needs a variable of exactly its own type. The
established compiler refuses every other call with C1113: any two different
types among `float`, `half`, `fixed`, `int`, `short`, `char`, `bool` and the
unsigned types, scalars and vectors alike, and also a `float` given to an
`out float2` or a `half3x3` given to an `out float3x3`. This compiler accepts
these calls in both profiles; only a wider vector given to a narrower parameter
is refused already. The acceptance is invalid and is not intended to become an
extension.

```cg
float get(inout fixed x) { x = 0.13; return x; }
// In the caller:
float a = 3.125;
float v = get(a); // Compiles with a warning; should be refused.
```

The fix comes in two steps:

1. A float variable given to an integer `inout` parameter loses its fraction,
   as in every other conversion to an integer, and every call of this kind gets
   a warning that names the parameter and both types:
   `C1113: actual parameter #1 is float, but the formal out parameter ("x") is fixed; a later version refuses this call`.
2. The next minor release refuses the call with C1113.

**What to do now:** give the call a variable of the parameter's type, and copy
the value before and after the call.

The six named witnesses are `fp_inout_float_0`, `fp_inout_float_1`,
`fp_out_float_1`, `vp_inout_float_0`, `vp_inout_float_1`, and
`vp_out_float_1`. The `_0` form reads the parameter; `_1` writes it first.
Runtime reduced-precision behavior remains a separate issue.

---

## Two libmstream samples click when their data ends

**Symptom:** `hello-mstream-2` ends with a slight pop, and
`hello-mstream-ready-effects` clicks once during its last part, the delay; the
echoes of the delay repeat that click a few times, each one quieter.

**Cause:** the samples, not the mixer. Both stop their stream in the middle of
a wave, with no fade. For `hello-mstream-ready-effects` this is measured in a
render of the whole sample: the output never reaches full scale and has no
other break.

**Planned:** a fade at the end of the data in both samples.
