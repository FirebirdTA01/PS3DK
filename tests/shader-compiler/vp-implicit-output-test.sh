#!/usr/bin/env bash
# A vertex out parameter without a semantic is written to the next free TEXCOORD.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-$here/../../tools/rsx-cg-compiler/build/rsx-cg-compiler}}"
python3 "$here/vp_implicit_output_check.py" "$compiler"
