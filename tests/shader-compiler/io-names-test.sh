#!/usr/bin/env bash
# The container records the names of inputs and outputs in capitals, with the bracket.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
[[ -x "$compiler" ]] || { echo 'FAIL: executable compiler required' >&2; exit 1; }
exec "${PYTHON:-python3}" "$here/io_names_check.py" "$compiler"
