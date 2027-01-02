# SPU GCC 16: forward-porting the Cell SPE backend

This is a design and status document, for contributors, on the forward-port of
the PS3 SPU (Cell Broadband Engine SPE) GCC backend from GCC 9.5.0 - the last
release that carried it - onto GCC 16, so that PPU and SPU share one GCC
release line.  The source is GCC 16.2.1, the fixed commit c918cc469 of the
`releases/gcc-16` branch (`docs/design/gcc-transition.md` says why); the port
was written against 16.1.0.  The port is the series in `patches/spu/gcc-16.x/`, applied by
`scripts/build-spu-toolchain.sh`, whose default it is; `--gcc=9` still builds
GCC 9.5.  The companion plan document is `docs/design/gcc-transition.md` (stage 3).

## 1. Goal and scope

Restore the SPU backend to a modern GCC release line (16) without changing the
PS3 SPU ABI.  The upstream SPU backend was removed; this port recovers it by
restoring the 9.5 backend sources and porting the project's patch series onto
the GCC 16 tree, then rebuilding the SDK's SPU objects and re-running the SPU
regression rows against the 9.5 baseline.  Scope is narrow: the SPU compiler
and its ABI; the PPU compiler is unchanged.

## 2. What was restored, and how

The upstream removal is commit `2f2aeda98f3` (2019-09-03, "Remove Cell
Broadband Engine SPU targets"); 273 files, about 34,000 lines.  The backend
itself - `gcc/config/spu` - is 21,104 lines.

Restore, not revert: the backend was brought back by copying the 9.5 release
sources, not by undoing the upstream removal commit.  Restored from
`releases/gcc-9.5.0`:

- `gcc/config/spu`
- `gcc/common/config/spu`
- `libgcc/config/spu`

Still present in the GCC 16 tree, not part of the removal, and therefore not
restored:

- the top-level `configure` `spu` stanza
- `config.sub`
- `real.cc` `spu_single_format`
- `rs6000/spu2vmx.h`

`gcc/config.gcc` listed `spu` as an unsupported target.  That entry is removed,
and the following are re-added: the `cpu_type`, `target` and the
`--with-arch` / `--with-tune` (cell, celledp) stanzas.  `spu` is added to the
`gcc/configure` (`.ac`) nop list, and the `libgcc/config.host` stanzas are
re-added.

Register allocation is unchanged from 9.5: the SPU backend uses the old reload
pass (`TARGET_LRA_P` false).  GCC 16 still ships reload (about 18 ports use
it), so no LRA conversion is needed for GCC 16.  The SPU backend never used
`cc0`.  Converting to LRA is an open item for whichever release removes
reload; see section 9.

## 3. API changes ported

Each row is one upstream change that a 9.5-era backend source no longer
compiles against, and what the port does about it.  "GCC <n>" is the release
the change landed in.

| Change | GCC version | What the SPU code does now |
|---|---|---|
| `.c` to `.cc` renames in `gcc/config/spu` | 12 | sources are C++ files |
| `spu.opt.urls` option-URL file is required beside every `.opt` | 14 | added |
| `FLOAT`/`DOUBLE`/`LONG_DOUBLE_TYPE_SIZE` macros are poisoned (no target may set them) | 15 | dropped; the default `TARGET_C_MODE_FOR_FLOATING_TYPE` gives SF/DF/DF, which is what the SPU ABI wants |
| `Report` option property removed | 11 | the `Report:` property is dropped from the option records the SPU backend declares |
| `params.h` and `TARGET_OPTION_DEFAULT_PARAMS` removed | 10 | replaced with `SET_OPTION_IF_UNSET` in the option override: `max-completely-peel-times` 4 when not unrolling, `max-pending-list-length` 128 |
| `resolve_overloaded_builtin` gained a `complain` argument | 15 | the three SPU overload diagnostics are emitted only when `complain` is set |
| the attribute table became `TARGET_GNU_ATTRIBUTES` | 14 | the SPU attributes are registered through `TARGET_GNU_ATTRIBUTES` |
| `smallest_int_mode_for_size` returns an `opt_scalar_int_mode` (`.require()`) | - | the return type is the `opt_scalar_int_mode` |
| `va_arg` uses `pass_va_arg_by_reference`, with `function_arg_info` | 10 | the SPU va-arg path is rewritten to `function_arg_info` |
| `emit_conditional_move` takes an `rtx_comparison` (not separate mode/cond) | 12 | the SPU `emit_conditional_move` signature is updated |
| a zero-operand insn generator is called with no arguments | - | the SPU zero-operand `define_insn` generators are called with no arguments |
| the vectorizer `init`/`add`/`finish`/`destroy` cost hooks were replaced by the `vector_costs` class | 12 | dropped; the default `vector_costs` behaves as the SPU's old `add_stmt_cost` did |
| argument hooks take `function_arg_info` (`function_arg`, `function_arg_advance`, `pass_by_reference`); `setup_incoming_varargs` additionally skips the advance for a C23 function with no named argument (`TYPE_NO_NAMED_ARGS_STDARG_P`) | 10, 13 | the SPU argument hooks are all rewritten to the new signature |
| legitimate-address hooks take a `code_helper` | 14 | the SPU legitimate-address hooks take a `code_helper` |
| `dbxelf.h` removed from `tm_file` lists | 13 (removed upstream) | dropped from the SPU `tm_file` |

## 4. Generic GCC fixes the port needed

Two fixes in shared GCC code (`gcc-16.x` patches 0017 and 0018):

- **Bit-field SUBREGs of hard registers.**  `store_bit_field_using_insv` and
  `extract_bit_field_using_extv` in `gcc/expmed.cc` created a lowpart SUBREG of
  a register without `validate_subreg` in their REG branch (their SUBREG branch
  already checked).  In GCC 16, `validate_subreg` checks hard registers through
  `can_change_mode_class`, and the SPU forbids 8-byte to 16-byte mode changes,
  so any complex-float argument or return (SCmode in a hard register) asserted
  in `gen_rtx_SUBREG`.  The fix gives up (returns false / `NULL_RTX`) when the
  subreg is invalid; the non-insv bit-field paths then handle it.

## 5. Behaviour kept from 9.5 on purpose

- **`-ftree-loop-distribute-patterns` stays off unless asked for**
  (patch 0038).  Since GCC 10 the pass runs at `-O2` / `-Os`, and it
  turns copy and clear loops into `memcpy` / `memset` calls.  Much SPU code
  links without a C library and lives in the 256 KB local store; a PSL1GHT MARS
  task module failed to link on the `memcpy` reference the pass emitted.
  GCC 9.5 ran the pass at `-O3`; the port keeps it off there too, because
  the vectorized loops measured faster than the calls on the console (the
  `bulk_copy` kernel of `hello-spu-codegen-bench` 51%, `record_gather`
  14%), at a code-size cost (four SPU programs of a large game port +7.1% at `-O3`).

- **late-combine runs at its GCC 16 default, guarded by a mode-dependent
  address hook** (patch 0040).  The late-combine pass (new in GCC 15) folded a
  DImode stack reload into the SImode truncation that used it
  (`return (int)u64;` returned the high word, `libsheap cellSheapQueryFree`).
  The root cause is that every SPU address is mode dependent - `lq` / `stq`
  move a whole quadword and ignore the low four address bits, and a value
  narrower than 16 bytes lives in the preferred slot of its register - so
  generic code that narrows a `MEM` in place is not correct on SPU.  Patch
  0040 defines `TARGET_MODE_DEPENDENT_ADDRESS_P` to return `true`, which
  stops `simplify_truncation` (of a `MEM`), `simplify_subreg`, combine's
  extraction narrowing, `convert_move` and reload of a `SUBREG` of a pseudo
  with a memory equivalent from folding the reload into the truncation.
  Legitimate non-zero sub-quadword reload offsets (the reload's own
  `si_hi_*` / `si_qi_*` / `hi_qi_*` slots and the `SI` -> `HI`/`QI` reads
  SPU emits for preferred-slot values) are untouched: they are still
  produced and still recognised, they are only no longer narrowed or
  widened in place against a wider `MEM`.  An explicit
  `-fno-late-combine-instructions` still disables the pass if a particular
  build wants it off.

- **C++ defaults to GNU C++17** (patches 0035, 0036).  GCC 16's default is GNU
  C++20.  When neither `-std=` nor `-ansi` is given, the SPU compiler selects
  `-std=gnu++17`, the same rule as the PPU compiler.  `libsupc++` keeps
  building as GNU C++20.

- **Decimal float: rejected.**  9.5 predefined the `__DEC32_*` macros but
  rejected `_Decimal32`; GCC 16 defines neither.  Both reject the type.

- **Loads move above stores to other objects, as in 9.5** (patch 0042).
  Every SPU scalar access is made on its 16-byte quadword through a reg+reg
  address.  Since GCC 10, alias analysis finds no base for a reg+reg
  address, and the backend dropped the access's object when it made the
  quadword access, so no two accesses could be told apart: loops copying
  between arrays ran one element at a time (`copy_words` at `-O3` 23%
  slower than 9.5 on the console).  The quadword access now keeps the
  object (the declaration, or one `MEM[(char *)ptr]` per pointer).

  **Limitation:** this assumes no two objects share a 16-byte quadword.
  The SPU alignment rules give every variable, constant and argument slot
  16-byte alignment, except a static variable with an `aligned` attribute
  below 16, which can share a quadword with a neighbour; stores to the two
  may then be reordered.  The compiler warns about such a definition of a
  writable variable (`-Wsub-quadword-align`, on by default; read-only and
  compiler-made objects are not reported, since only two stores can be
  reordered, nor the pointer lists in `.ctors`, `.dtors`, `.init_array`,
  `.fini_array` and `.tm_clone_table`, which nothing stores to at run time
  on the SPU; libitm, which sorts `.tm_clone_table` in place, has no SPU
  port): use `aligned(16)` or more for SPU data.  Two words of one array reached through `restrict` pointers are
  safe: the read-modify-write of a sub-quadword store keeps no object when
  its pointer carries `restrict` information, since `restrict` promises
  only that the scalar objects do not overlap.  GCC 9.5 and earlier SPU compilers had the same exposure, without
  the warning.

## 6. The project patch series on GCC 16

`patches/spu/gcc-16.x/` holds 62 patches:

| Patches | Contents |
|---|---|
| 0001-0016 | wiring the restored backend into the build, and the API ports of section 3 |
| 0017-0018 | the generic `expmed.cc` fixes of section 4 |
| 0019-0033 | the 15-patch `patches/spu/gcc-9.5.0/` series, in its original order: 14 applied as they were, 0013 (intptr types, now 0033) ported by hand |
| 0034 | the `Report` property dropped from the option records the 9.5 series adds |
| 0035-0036 | the GNU C++17 default of section 5 |
| 0037 | target builtins read `DECL_MD_FUNCTION_CODE` |
| 0038 | no loop-pattern distribution by default (section 5), set in the target optimization table so that `optimize` attributes and pragmas get it too |
| 0039 | `vmx2spu.h` compiles in C++ (port of the 9.5-series 0005) |
| 0040 | `TARGET_MODE_DEPENDENT_ADDRESS_P` defined to return `true` so that late-combine (and other generic passes) do not narrow or widen an SPU `MEM` in place - the real fix behind the late-combine default of section 5 |
| 0041 | No dual-issue nop padding at `-Os` (per function, `opt_for_fn` `optimize_size`) unless `-mdual-nops` is given; `-O1`/`-O2`/`-O3` output unchanged |
| 0042 | Quadword accesses keep the object the scalar access names (section 5), so loads move above stores to other objects again; `-Wsub-quadword-align` warns about a static variable aligned below 16 bytes |
| 0043 | New hook `TARGET_ADDRESS_MISALIGN_COST`: ivopts charges the add a sub-quadword `lqx` needs when neither the base nor the index is quadword aligned (not in loops of at most 8 trips); `copy_words` -9.1% at `-O2` ([note](spu-perf/spu-address-misalign-cost.md)) |
| 0044 | A branch on a `QImode` compare (not against zero) compares the extended word, so no `xsbh` before the branch; `state_machine` -2.9% at `-O2` and `-O3` ([note](spu-perf/spu-byte-compare-branch.md)) |
| 0045 | The 0043 charge also applies in a short loop whose trip count is a constant, when optimized for speed; `particles` -3.8% at `-O2` ([note](spu-perf/spu-address-misalign-cost.md)) |
| 0046 | libstdc++: the SPU has no `getentropy` or `arc4random` |
| 0047 | Inheritance thunks get their label |
| 0048 | `spu_sel` takes a byte mask for every type |
| 0049 | No thread-safe guards for function-local statics |
| 0050 | libstdc++: the C headers also declare the names in `std` |
| 0051 | `-mraw` links `libspuraw` |
| 0052 | The PS3 `_exit` is linked before the one of libgloss |
| 0053 | `vec_set` accepts an index in a register, as GCC 11 and later use it for `v[i] = x`; before, that was an internal error |
| 0054 | `vec_cmp`, `vec_cmpu` and `vcond_mask`: GCC 15 removed the `vcond` patterns the 9.5 backend had, so a comparison of two vectors was done element by element (22 to 135 instructions instead of 1 to 4) and no loop with a condition was vectorised. Also `smin`, `smax`, `umin` and `umax` for vectors, and a branch on "any element differs" for loops that end early ([note](spu-perf/spu-vector-compare.md)) |
| 0055 | `vec_realign_load` only for whole quadwords. A copy of 2 to 8 bytes between neighbouring elements, from an address of unknown alignment, used the mask for quadwords and read other bytes (wrong code at `-O2` and `-O3`) |
| 0056 | An unaligned load keeps its last whole vector for the next iteration, with one mask for the loop, only when the accesses move by whole vectors and nothing stores to it in between (wrong code at `-O3`). Has the change of PPU patch 0082; the rest is PPU patch 0103 |
| 0057, 0058 | Dropped: the backports of GCC PR127407 and PR125291 are in the fixed branch commit |
| 0059 | Backport of GCC PR128322 from the main line: a read after stores that cover a bit-field only in part took padding bits for the value (wrong code at `-O1` and above). PPU patch 0107. Drop it when the branch commit has it |
| 0060 | Backport of GCC PR128482 from the main line: the value after a loop was computed from a step that had overflowed (wrong code at `-O1` and above). PPU patch 0108. Drop it when the branch commit has it |
| 0061 | `spu_expand_atomic_op`: when the result register is the value operand or addresses the memory, the old value is loaded into a fresh register. `x = __atomic_fetch_add(&m, x, ...)` computed old + old (wrong code at `-O1` and above). The PPU counterpart is patch 0109 |
| 0062 | `reg_scan` marks a register as an aligned pointer only when it is set once. A byte stored at the start of the frame + i could go to offset 0 (wrong code at `-O3`). GCC's main line has the same code |
| 0063 | The vectorizer's masks for an operation done in one 128-bit word are unsigned. In `-x` of two 64-bit integers the borrow went from one into the other (wrong code at `-O3`). GCC's main line has the same code |
| 0064 | `negv2di2`: `-x` of two 64-bit integers takes 6 instructions instead of 15, and the vectorizer no longer needs 128-bit words for it |

The restored 9.5 backend itself is not in the series: the build script copies
`gcc/config/spu`, `gcc/common/config/spu` and `libgcc/config/spu` from
`releases/gcc-9.5.0` before applying it.

The ABI after the series is checked by static asserts: plain `char` signed;
`wchar_t` 16-bit; `intptr_t` `int`; `uintptr_t` `unsigned int`; `size_t`
`unsigned long`; `(vec_int4)(1,2,3,4)` vector-literal syntax;
`spu_splats((uintptr_t)p)`.

## 7. Build configuration

- **newlib 4.4.0**, with `patches/spu/newlib-4.x/` (5 patches; 0005 passes the
  fourth thread argument to `main`).  newlib 4.4 has two implicit function
  declarations (`signal.c` `getpid`, `__dprintf.c` `write`); these are errors
  since GCC 14, so newlib is built with
  `-Wno-error=implicit-function-declaration`.
- **libstdc++** needs `--disable-libstdcxx-backtrace`: `std::stacktrace`
  requires `mmap`, which the SPU does not have.
- **`--with-newlib`** makes libstdc++ use its fixed newlib configuration.
- **`--enable-multilib`** keeps the pic multilib (patch 0027).
- The GCC 16 build uses its own build root (`spu-gcc16`, and
  `spu-gcc16-<host>` for a cross-hosted build), so it never shares a tree with
  the 9.5 build; `--clean` removes only the selected root.

## 8. Validation status

| Stage | Contents | Status |
|---|---|---|
| 0 | restore + `configure` | DONE |
| 1 | `cc1` builds | DONE |
| 2 | `libgcc`, `libc`, `libm`; a C program links | DONE |
| 3 | the series, ABI asserts, C++ with libstdc++, `gnu++17` default | DONE |
| 4 | SDK rebuilt with the GCC 16 SPU compiler (built by the script from a clean tree); the SPU regression rows in RPCS3 | 25/25 PASS, the same as the 9.5 control, on the compiler built from the first version of the series (39 patches), and again on the compiler built from the current series (38 patches): 25/25 PASS both times |

Size against 9.5, measured on the first-series compiler only: SPU images
+1.09%, the SDK SPU libraries +2.27%.

The current series (38 patches) was checked separately: built by the script
from a clean tree; the option-default test passes in compiler mode; five probe
sources give the same assembly as the earlier compiler at `-O0`, `-O2`, `-Os`
and `-O3`; and `libc`/`libg` code is unchanged, while `libgcc` differs in one
member (`hardcfr.o`, whose `#pragma GCC optimize` no longer turns the two
passes back on).  The SDK was then rebuilt with it and the stage-4 rows rerun:
25/25 PASS.

## 9. Open items

- Restoring the `gcc.target/spu` testsuite.
- The late-combine fault (section 5).
- A Windows-hosted SPU GCC 16 cross build, and release packaging.
- Hardware runs of SPU code built by GCC 16.
- **LRA.**  The SPU backend uses the old reload pass, which GCC 16 still
  ships.  When upstream removes reload, the backend needs `TARGET_LRA_P` with
  its constraints and secondary reloads reworked.  The SPU backend never used
  `cc0`.
