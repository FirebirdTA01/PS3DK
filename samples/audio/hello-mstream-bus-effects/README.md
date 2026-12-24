# libmstream's effects for whole buses

Plays one melody, twice as loud on the left as on the right, through the
ready-made effects that are made for the channels of a bus, 2.5 seconds each:
a parametric equaliser, a compressor on samples, a graphic equaliser, a
compressor on bands, and a send to an echo on another bus.  At the end the
melody stops and the echoes fade.

## What it shows

- `para_eq`: three filters in a row for each side (`cellMSFXParaEQInit`).
- `eq`: a gain for each of the 512 bands, read from the program's memory while it
  plays (`cellMSFXEQInit`).
- `meter`: the level of each side, measured after the effects in the slots before
  it (`cellMSFXMeterInit`).
- `multi_compressor_TD` with both sides listening to both: the louder side decides
  for both, and the balance stays.  `multi_compressor` with each side on its own:
  the louder side is turned down more.  Each takes two slots.
- `aux_send` on the stream and `aux_return` with a `delay` on SUB-BUS 3: the way
  many sounds share one effect.  The sends are turned off before the return is
  taken out.
- Effects that work on samples and effects that work on frequencies need different
  buses (`cellMSCoreRoutingInit`), and a stream feeds one kind only.

## Result

The program adds up the energy of each side of the mixed sound and fails unless the
energy and the balance change the way the settings say, and the meter shows the
level that was mixed.  It prints `MSTREAMBUS_OK` and exits by itself.
