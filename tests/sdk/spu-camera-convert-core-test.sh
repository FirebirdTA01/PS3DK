#!/usr/bin/env bash
# hello-spu-camera-convert SPU teardown and verdict (convert_core.c) on the
# host: the exact call order of a clean exit, of a failed exit mailbox, of
# threads that never post EXITING, of a failed terminate (no join, nothing
# released), of a failed join, of a failed destroy or image close after a
# join (still quiesced), of an unexpected join cause or exit status; and the
# verdict, where no camera counts only with a clean camera and SPU teardown.
# Also checks the sample's packaged layout.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
src=$root/samples/vision/hello-spu-camera-convert/source
out=$(mktemp -d)
trap 'rm -f "$out/mock" "$out/mock.exe"; rmdir "$out" 2>/dev/null || true' EXIT
cc=${CC:-cc}
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -I"$src" -o "$out/mock" "$here/spu-camera-convert-core-mock.c" "$src/convert_core.c"
"$out/mock"
python3 "$here/sample-package-layout-test.py" samples/vision/hello-spu-camera-convert
