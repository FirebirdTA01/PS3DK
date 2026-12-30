#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
src="$root/tools/rsx-cg-compiler/src"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++17 -O0 -ffunction-sections -fdata-sections \
    -DRSX_FP_CHECK_FOLD_RESTART -I"$src" -I"$src/nv40" \
    -I"$src/cg_frontend" -I"$src/cg_frontend/ir" \
    -I"$src/cg_frontend/frontend" -I"$src/cg_frontend/common" \
    "$root/tests/shader-compiler/fp-modifier-restart-test.cpp" \
    "$src/cg_frontend/ir/ir.cpp" -Wl,--gc-sections -o "$work/probe"
"$work/probe"
