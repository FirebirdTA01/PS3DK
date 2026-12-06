#!/usr/bin/env bash
# hello-ppu-camera-events capture logic (events_core.c) against a mock camera,
# event queue and clock on the host: a clean run, then the progress deadline
# (unrelated-only, malformed-only, repeated empty reads, a queue that never
# drains), device ownership (a mixed-device batch must hand back exactly
# device 0's buffers; a foreign detach is ignored, device 0's fails), and
# failure kept apart from cancellation (an error then a quit, a callback error
# while waiting for attach, quit with a stop or close failure, a container or
# drain failure, and a malformed frame, backwards timestamp or failed
# hand-back followed by a quit: all must fail, never QUIT or OK).  Also checks the sample's
# packaged layout.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
src=$root/samples/vision/hello-ppu-camera-events/source
out=$(mktemp -d)
trap 'rm -f "$out/mock" "$out/mock.exe"; rmdir "$out" 2>/dev/null || true' EXIT
cc=${CC:-cc}
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -I"$src" -o "$out/mock" "$here/camera-events-core-mock.c" "$src/events_core.c"
"$out/mock" | grep -v '^CAMERA_EVENTS_'
python3 "$here/sample-package-layout-test.py" samples/vision/hello-ppu-camera-events
