# SPU late-combine regression fixtures (t_lc-spu-fix-a)

Plain-C fixtures (C89/C99) for the SPU late-combine `lqd`/`stqd` narrow-move
defect.  Eight files in two roles:

| File         | Role        | Narrow-part byte offset in quadword slot |
|-------------:|-------------|------------------------------------------|
| `lc_qi.c`    | reproducer  | 7                                        |
| `lc_hi.c`    | reproducer  | 6                                        |
| `lc_si.c`    | reproducer  | 4                                        |
| `lc_sf.c`    | reproducer  | 4                                        |
| `lc_di.c`    | control     | 0 (w[0])                                 |
| `lc_df.c`    | control     | 0 (w[0])                                 |
| `lc_di_hi.c` | reproducer  | 8 (w[1])                                 |
| `lc_df_hi.c` | reproducer  | 8 (w[1])                                 |

## Rule (from `spu_split_load`, spu.cc:4693)

A bare `lqd` leaves the narrow value in the preferred slot only when
`(addr & 15) == 4 - size` (for `size < 4`; `DI`/`DF` special-cased to 0).

| Mode | Size (bytes) | Bare lqd needs offset |
|------|:-----------:|:---------------------:|
| QI   | 1           | 3                     |
| HI   | 2           | 2                     |
| SI   | 4           | 0                     |
| SF   | 4           | 0                     |
| DI   | 8           | 0                     |
| DF   | 8           | 0                     |

The fixture's narrow part sits at a different offset in the quadword slot
(big-endian 64-bit value at offset 0: low byte at byte 7, low word at bytes
6-7, low int at bytes 4-7).  Mismatch of the two columns = a bare `lqd` at
that location is the miscompile.

## How each file works

- `extern volatile unsigned long long g_arr[56];` — 56 callee-clobbered
  values are loaded into locals before `clobber()`.
- 56 > 48 SPU callee-saved registers ($80-$127) forces local-store spills.
- `clobber()` (extern, not defined here) must clobber SPU registers.
- After `clobber()`, all values are reloaded; the sum (or XOR both halves
  of the 16-byte slot) is the result; the narrow part is cast to the
  named type.
- DI/DF files use `w[2]` for the 16-byte slot; `w[0] ^ w[1]` keeps both
  halves live so the quadword spill is not optimized away.

## Build / validate

```
spu-elf-gcc -O2 -c lc_<m>.c
spu-elf-gcc -O2 -flate-combine-instructions -c lc_<m>.c
spu-elf-objdump -d *.o | grep -nE "lqd|stqd|rot|bpermd"
```

A bare `lqd` in the reload of the narrow part where the offset does not
match the "Bare lqd needs offset" column is the miscompile.  Controls
should always use a bare `lqd`.
