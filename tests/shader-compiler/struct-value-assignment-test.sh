#!/usr/bin/env bash
# A whole struct assigned to a declared struct variable or an out parameter gives it every member.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-$here/../../tools/rsx-cg-compiler/build/rsx-cg-compiler}}"
python3 "$here/struct_value_assignment_check.py" "$compiler"
