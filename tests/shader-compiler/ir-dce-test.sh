#!/usr/bin/env bash
# Run the pass on hand-built IR, independently of the front end and code generator.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
src="$here/../../tools/rsx-cg-compiler/src/cg_frontend"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++17 -O0 -ffunction-sections -fdata-sections \
    -I"$src" -I"$src/common" -I"$src/frontend" -I"$src/ir" \
    "$here/ir-dce-test.cpp" "$src/ir/ir_passes.cpp" -Wl,--gc-sections -o "$work/ir-dce"
"$work/ir-dce"
