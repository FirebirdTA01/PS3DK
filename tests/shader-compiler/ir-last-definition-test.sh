#!/usr/bin/env bash
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
src="$here/../../tools/rsx-cg-compiler/src/cg_frontend"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
"${CXX:-c++}" -std=c++17 -O1 -Wall -Werror \
    -I"$src" -I"$src/common" -I"$src/frontend" -I"$src/ir" \
    "$here/ir-last-definition-test.cpp" -o "$work/lookup"
"$work/lookup"
