#!/usr/bin/env bash
# The kernels of libedgegeom on the build host, against plain versions written
# from the description of the formats.  Needs GCC 12 or later (vector extensions
# in C++17) and python3; skips without them.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
sdk=$here/../../sdk
cxx=${CXX:-g++}
command -v "$cxx" >/dev/null 2>&1 || { echo "SKIP: no C++ compiler ($cxx)"; exit 0; }
command -v python3 >/dev/null 2>&1 || { echo "SKIP: no python3"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
"$cxx" -std=c++17 -O2 -Wall -Wextra -Werror -shared -fPIC -I"$sdk/include" -I"$sdk/libedge/src" \
    -o "$tmp/kernels.so" "$here/edgegeom-codec-shim.cpp" "$sdk"/libedge/src/geom_{formats,indexes,skin,cull}.cpp
python3 -I "$here/edgegeom-codec-test.py" "$tmp/kernels.so"
echo "PASS: edgegeom-codec-test"
