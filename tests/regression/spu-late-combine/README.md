# SPU late-combine regression fixtures (t_lc-spu-fix-a)

Plain-C fixtures for the SPU late-combine `lqd`/`stqd` narrow-move defect.
Six files, one per mode: `lc_qi.c`, `lc_hi.c`, `lc_si.c`, `lc_sf.c`,
`lc_di.c`, `lc_df.c`.

Each file declares `extern void clobber (void);` (not defined here) and
provides a function `f_<m>` that keeps a 64-bit (or 16-byte) value live
across `clobber()` and returns its narrow part as the named type. The
compiler must spill the value to local store and reload the narrow part;
the reload is the pattern that the unguarded `_mov<m>` / `_movdi`
alternatives miscompile into a bare `lqd`.

## Rule for the expected byte offset (rule 2)

`spu_split_load` (spu.cc:4693) uses `rot_amt = size - 4` for `size < 4`,
so a bare `lqd` leaves the narrow value in the preferred slot only when
`(addr & 15) == 4 - size`.  Therefore, the expected byte offset of the
narrow part inside its (16-byte) quadword slot is:

| Mode | Size (bytes) | Expected byte offset in quadword |
|------|:-----------:|:-------------------------------:|
| QI   | 1           | 3                               |
| HI   | 2           | 2                               |
| SI   | 4           | 0                               |
| SF   | 4           | 0                               |
| DI   | 8           | 0                               |
| DF   | 8           | 0                               |

## Build / test

```
spu-elf-gcc -O2 -c lc_<m>.c                          # without -flate-combine-instructions
spu-elf-gcc -O2 -flate-combine-instructions -c lc_<m>.c
spu-elf-objdump -d *.o | grep -nE "lqd|stqd|rot|bpermd"
```

A bare `lqd` in the reload of the narrow part where the offset does not
match the expected value in the table is the miscompile.

For DI and DF the test uses a 16-byte value (array of two 64-bit elements);
the returned 64-bit part is the low half (byte 0-7 of the 16-byte source),
which is the preferred slot for an 8-byte narrow part under the rule above.
