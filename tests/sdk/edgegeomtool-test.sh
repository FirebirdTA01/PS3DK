#!/usr/bin/env bash
# libedgegeomtool on the build host: its buffers are read again with the kernels of
# libedgegeom.  Needs GCC 12 or later (vector extensions in C++17); skips without g++.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
sdk=$here/../../sdk
cxx=${CXX:-g++}
command -v "$cxx" >/dev/null 2>&1 || { echo "SKIP: no C++ compiler ($cxx)"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
flags="-std=c++17 -O2 -Wall -Wextra -Werror ${SANITIZE:-} -I$sdk/include -I$sdk/libedge/src"
# As the Makefile of the library does it.
for f in buffers partition scene; do
    "$cxx" $flags -fno-exceptions -fno-rtti -c -o "$tmp/$f.o" "$sdk/libedge/src/geomtool_$f.cpp"
done
"$cxx" $flags -o "$tmp/test" "$here/edgegeomtool-test.cpp" "$sdk"/libedge/src/geom_{formats,indexes}.cpp "$tmp"/{buffers,partition,scene}.o
"$tmp/test"
echo "PASS: edgegeomtool-test"
