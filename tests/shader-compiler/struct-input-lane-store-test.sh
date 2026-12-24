#!/usr/bin/env bash
# A lane write to a struct entry input reaches every later read (both profiles).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-$here/../../tools/rsx-cg-compiler/build/rsx-cg-compiler}}"
python3 "$here/struct_input_lane_store_check.py" "$compiler"
