#!/usr/bin/env bash
# The raw deflate encoder and decoder of libedgezlib against zlib, on the build
# host: round trips at all levels, streams from zlib, buffers of the exact size,
# and damaged streams, where both must come to the same verdict.  Needs a C
# compiler and python3; skips without them.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$here/../../sdk/libedgezlib/src
cc=${CC:-cc}
command -v "$cc" >/dev/null 2>&1 || { echo "SKIP: no C compiler ($cc)"; exit 0; }
command -v python3 >/dev/null 2>&1 || { echo "SKIP: no python3"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
"$cc" -O2 -Wall -Wextra -Werror -shared -fPIC -o "$tmp/codec.so" "$src/inflate_raw.c" "$src/deflate_raw.c"
python3 -I "$here/edgezlib-codec-test.py" "$tmp/codec.so" "$here/../../AGENTS.md" "$tmp/codec.so"
echo "PASS: edgezlib-codec-test"
