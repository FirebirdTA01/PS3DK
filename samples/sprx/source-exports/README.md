# sample-sprx-source-exports

A PRX module that declares everything in its C and C++ sources, and a program
that loads it:

- `module/math.c`: name, version, entry points, two libraries
  (`SYS_LIB_DECLARE`), two functions (`SYS_LIB_EXPORT`) and one variable
  (`SYS_LIB_EXPORT_VAR`).
- `module/state.cpp`: a second source file that exports one more function.
- `ps3_prx_stub_library(... MODULE source_exports LIBRARY src_math)` makes the
  import archive from the built module, so there is no `exports.S` and no
  `exports.yml`.
- `loader/main.c`: calls the functions, and reads and writes the variable
  through its `src_factor_vslot` slot.

Use this form for a module of your own. Use `exports.S` and `exports.yml`
(see `../module-export`) when the NIDs are not the hash of the names, or when
the YAML already exists.

Expected output: one `SRCEXP PASS` line per check, then `SRCEXP_ALL_PASS`.
A `.self` loads `source_exports.sprx`; a `.fake.self` needs
`source_exports.fake.sprx`.
