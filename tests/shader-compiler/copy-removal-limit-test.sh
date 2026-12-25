#!/usr/bin/env bash
# copy-removal-limit-test: builds copy-removal-limit-test.cpp with the step
# that takes copies out of a fragment program (nv40_fp_reassign.cpp) and runs
# it on finished programs with many registers.  Exit 0 iff every case passed.
#
# Honors CXX (defaults to c++) and RSX_SYSROOT as lane-remap-test.sh does.
set -euo pipefail
repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
work="$(mktemp -d "${TMPDIR:-/tmp}/ps3dk-copy-limit.XXXXXX")"
trap 'rm -rf "$work"' EXIT
src="$repo_root/tools/rsx-cg-compiler/src"

args=(-std=c++17 -O1 -Wall -Werror -I"$src" -I"$src/nv40"
      -I"$src/cg_frontend" -I"$src/cg_frontend/ir" -I"$src/cg_frontend/frontend")
[[ -z "${RSX_SYSROOT:-}" ]] || args+=(--sysroot="$RSX_SYSROOT")
"${CXX:-c++}" "${args[@]}" "$repo_root/tests/shader-compiler/copy-removal-limit-test.cpp" \
    "$src/nv40/nv40_fp_reassign.cpp" -o "$work/test"
"$work/test"
