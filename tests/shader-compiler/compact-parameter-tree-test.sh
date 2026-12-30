#!/usr/bin/env bash
# The parameter list of compact CGB containers, and what libcgb and PSGL find in it.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
root="$(cd "$here/../.." && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
[[ -x "$compiler" ]] || { echo 'FAIL: executable compiler required' >&2; exit 1; }
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -I"$root/sdk/include" -I"$root/sdk/libPSGL/src" \
    "$here/cgb_map_names.c" "$root/sdk/libcgb/src/cgb_parse.c" "$root/sdk/libPSGL/src/cg_runtime.c" -o "$work/cgb-map-names"
"${PYTHON:-python3}" "$here/compact_parameter_tree_check.py" "$compiler" "$work/cgb-map-names"
