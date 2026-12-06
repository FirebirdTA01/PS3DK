#!/usr/bin/env bash
# hello-ppu-camera-settings startup logic (settings_core.c) against a mock
# camera on the host: a clean control, then injected faults - restore set
# failure, restore keeping the wrong value, failed read-back, failed and
# ignored auto-mode disable - each of which must fail the startup check.
# Also checks that the sample's sources reach no file outside the packaged
# samples tree (sample-package-layout-test.py).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
src=$root/samples/vision/hello-ppu-camera-settings/source
out=$(mktemp -d)
trap 'rm -f "$out/mock" "$out/mock.exe"; rmdir "$out" 2>/dev/null || true' EXIT
cc=${CC:-cc}
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -I"$src" -o "$out/mock" "$here/camera-settings-core-mock.c" "$src/settings_core.c"
"$out/mock" | grep -v '^SETTINGS_'
python3 "$here/sample-package-layout-test.py" samples/vision/hello-ppu-camera samples/vision/hello-ppu-camera-settings
