#!/usr/bin/env bash
# libedgeanimtool on the build host: its files are read again with the kernels of
# libedgeanim.  Needs GCC 12 or later (vector extensions in C++17); skips without g++.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
sdk=$here/../../sdk
cxx=${CXX:-g++}
command -v "$cxx" >/dev/null 2>&1 || { echo "SKIP: no C++ compiler ($cxx)"; exit 0; }
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT
# Only the headers of Edge: the others are for the PS3.
mkdir -p "$tmp/include/edge"
cp -r "$sdk"/include/edge/{anim,libedgeanimtool} "$sdk"/include/edge/*.h "$tmp/include/edge/"
"$cxx" -std=c++17 -O2 -Wall -Wextra -Werror ${SANITIZE:-} -I"$tmp/include" -I"$sdk/libedge/src" -o "$tmp/test" \
    "$here/edgeanimtool-test.cpp" "$sdk"/libedge/src/animtool_{common,packing,skeleton,animation}.cpp \
    "$sdk"/libedge/src/anim_{blend,evaluate,space}.cpp
TEST_TMP=$tmp "$tmp/test"
echo "PASS: edgeanimtool-test"
