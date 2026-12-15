# input/

`hello-ppu-gem-basic` reads Move buttons, trigger and inertial records without
a camera. It includes bounded rumble, sphere colour controls and GEM/SPURS
cleanup in both ABIs. See its [README](hello-ppu-gem-basic/README.md)
for controls and opt-in runtime checks. Hardware IMU, rumble and sphere colour
verification is pending; emulator checks cover API/input/lifecycle only.

`ds3-bench` prints DualShock 3 buttons, sticks and pressure values and fires
200 ms rumble pulses on the small and large motors, with port selection,
pressure-mode restore and reconnect handling. See its
[README](ds3-bench/README.md) for controls. Hardware verification is
pending.

| Sample | Validates | Status |
|---|---|---|
| [`hello-ppu-gem-basic`](hello-ppu-gem-basic/README.md) | reads Move buttons, trigger and inertial records without a camera, bounded rumble, sphere colour controls and GEM/SPURS cleanup in both ABIs |  |
| [`ds3-bench`](ds3-bench/README.md) | DualShock 3 buttons, sticks, pressure values and 200 ms rumble pulses on small and large motors, with port selection, pressure-mode restore and reconnect handling |  |
| [`hello-ppu-padfilter`](hello-ppu-padfilter/README.md) | `libpadfilter`: smooths a jittering test signal with all three cutoffs (self-checking), then prints raw and filtered motion sensor values of pad 0 |  |
