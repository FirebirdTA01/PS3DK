#!/usr/bin/env bash
# hello-ppu-camera-raw's Bayer demosaic and order finder (bayer.c) on the
# host: flat colours round-trip exactly in all four orders, the finder
# recovers each order with a clear margin, bad arguments are refused.  Also
# checks the sample's packaged layout.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
src=$root/samples/vision/hello-ppu-camera-raw/source
out=$(mktemp -d)
trap 'rm -f "$out/mock" "$out/mock.exe"; rmdir "$out" 2>/dev/null || true' EXIT
cc=${CC:-cc}
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -I"$src" -o "$out/mock" "$here/camera-raw-bayer-mock.c" "$src/bayer.c" -lm
"$out/mock"
python3 "$here/sample-package-layout-test.py" samples/vision/hello-ppu-camera-raw
