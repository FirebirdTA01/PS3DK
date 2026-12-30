#!/usr/bin/env bash
# Bracketed semantic names preserve the bracket in the recorded semantic string.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
[[ -x "$compiler" ]] || { echo 'FAIL: executable compiler required' >&2; exit 1; }
exec "${PYTHON:-python3}" "$here/bracket_names_check.py" "$compiler"
