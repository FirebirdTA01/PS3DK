#!/usr/bin/env bash
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
src="$root/tools/rsx-cg-compiler/src"
cg="$src/cg_frontend"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++17 -O0 -I"$src" -I"$cg" -I"$cg/common" -I"$cg/frontend" -I"$cg/ir" \
    "$root/tests/shader-compiler/inline-swizzle-test.cpp" \
    "$cg/ir/"{ir,ir_builder}.cpp "$cg/common/"{errorHandler,memoryPool}.cpp \
    "$cg/frontend/"{lexer,parser,semantic,nested_arrays,struct_returns,symbol_table,types}.cpp \
    -o "$work/inline-test"
"$work/inline-test"
