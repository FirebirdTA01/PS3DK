#!/usr/bin/env bash
# The block encoder and decoder of libedgedxt on the build host, against a plain
# decoder written from the description of the format.  Needs GCC 12 or later
# (vector extensions in C++17) and python3; skips without them.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
src=$here/../../sdk/libedge/src
cxx=${CXX:-g++}
command -v "$cxx" >/dev/null 2>&1 || { echo "SKIP: no C++ compiler ($cxx)"; exit 0; }
command -v python3 >/dev/null 2>&1 || { echo "SKIP: no python3"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
"$cxx" -std=c++17 -O2 -Wall -Wextra -Werror -shared -fPIC -I"$here/../../sdk/include-spu" \
    -o "$tmp/codec.so" "$src/dxt_compress.cpp" "$src/dxt_decompress.cpp"
python3 -I "$here/edgedxt-codec-test.py" "$tmp/codec.so"
echo "PASS: edgedxt-codec-test"
