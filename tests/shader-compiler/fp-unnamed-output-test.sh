#!/usr/bin/env bash
# Each fragment out parameter without a semantic is written to its own COLOR.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-$here/../../tools/rsx-cg-compiler/build/rsx-cg-compiler}}"
python3 "$here/fp_unnamed_output_check.py" "$compiler"
