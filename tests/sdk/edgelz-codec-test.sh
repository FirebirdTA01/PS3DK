#!/usr/bin/env bash
# The LZMA decoder of libedgelzma and the LZO1X encoder and decoder of libedgelzo
# on the build host: streams from liblzma and liblzo2, buffers of the exact size,
# and damaged streams, where both must come to the same verdict.  Needs a C
# compiler and python3 with lzma; skips without them.  Without liblzo2 the LZO
# code is only compared with itself.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$here/../../sdk/libedge/src
cc=${CC:-cc}
command -v "$cc" >/dev/null 2>&1 || { echo "SKIP: no C compiler ($cc)"; exit 0; }
command -v python3 >/dev/null 2>&1 && python3 -I -c 'import lzma' 2>/dev/null \
    || { echo "SKIP: no python3 with lzma"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
"$cc" -O2 -Wall -Wextra -Werror -shared -fPIC -o "$tmp/codec.so" \
    "$src/lzma_decode.c" "$src/lzo1x_decode.c" "$src/lzo1x_encode.c"
python3 -I "$here/edgelz-codec-test.py" "$tmp/codec.so" "$here/../../AGENTS.md" "$tmp/codec.so"
echo "PASS: edgelz-codec-test"
