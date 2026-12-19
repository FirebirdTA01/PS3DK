# `libpadfilter`: low-pass filter for pad motion sensors

| | |
|---|---|
| Header | `<cell/padfilter.h>` |
| Link with | `-lpadfilter` (PPU, ILP32 and LP64) |
| Sample | `samples/input/hello-ppu-padfilter` |
| Test | `tests/sdk/padfilter-test.sh` |

The motion sensors of a DualShock 3 report 10-bit values (0 to 1023, about 512
at rest) with a few counts of noise. `libpadfilter` smooths one such value with
a second-order Butterworth low-pass filter.

| Call | Does |
|---|---|
| `cellPadFilterIIRInit(sos, cutoff)` | Clears the state and selects a cutoff. Returns `CELL_PADFILTER_ERROR_INVALID_PARAMETER` for an unknown cutoff or a null pointer, and then leaves `sos` unchanged. |
| `cellPadFilterIIRFilter(sos, in)` | Takes the next reading and returns the filtered value, limited to 0 to 1023. |

| Cutoff | Fraction of the Nyquist frequency | At 60 readings a second |
|---|---|---|
| `CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_050` | 0.50 | 15 Hz |
| `CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_020` | 0.20 | 6 Hz |
| `CELL_PADFILTER_IIR_CUTOFF_2ND_LPF_BT_010` | 0.10 | 3 Hz |

## When to use it

- **Use it** for motion sensor axes that drive something visible, such as tilt
  steering. Use one `CellPadFilterIIRSos` per axis and one call per new reading.
- **Leave it out** for analog sticks and pressure values (0 to 255: the filter
  assumes a rest position of 512) and for shake detection, because it removes
  the fast movement you are looking for.

## Behaviour

- The state starts at the rest position, so the first outputs move from 512
  towards the input. At the 0.10 cutoff this takes about 20 readings.
- Input is expected to be 0 to 1023. Larger values are not checked: the 32-bit
  sums wrap, and the output is then meaningless but still 0 to 1023.
- The filter uses integer arithmetic only. A call is a few multiplications and
  no memory allocation; `sos` is 32 bytes. Different `sos` objects can be used
  from different threads.
