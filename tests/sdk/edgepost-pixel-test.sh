#!/usr/bin/env bash
# The pixel functions of libedgepost on the build host, against plain versions
# written from the description of each function.  Needs GCC 12 or later (vector
# extensions in C++17) and python3; skips without them.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
sdk=$here/../../sdk
cxx=${CXX:-g++}
command -v "$cxx" >/dev/null 2>&1 || { echo "SKIP: no C++ compiler ($cxx)"; exit 0; }
command -v python3 >/dev/null 2>&1 || { echo "SKIP: no python3"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
"$cxx" -std=c++17 -O2 -Wall -Wextra -Werror -shared -fPIC -I"$sdk/include" -I"$sdk/libedge/src" \
    -o "$tmp/kernels.so" "$here/edgepost-pixel-shim.cpp" "$sdk"/libedge/src/post_{blur,convert,resample,rops}.cpp
python3 -I "$here/edgepost-pixel-test.py" "$tmp/kernels.so"
echo "PASS: edgepost-pixel-test"
