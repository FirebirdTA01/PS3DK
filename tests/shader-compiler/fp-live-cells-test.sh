#!/usr/bin/env bash
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
args=(-std=c++17 -O1 -Wall -Werror -I"$here/../../tools/rsx-cg-compiler/src/nv40")
[[ -z "${RSX_SYSROOT:-}" ]] || args+=(--sysroot="$RSX_SYSROOT")
"${CXX:-c++}" "${args[@]}" "$here/fp-live-cells-test.cpp" -o "$work/test"
"$work/test"
