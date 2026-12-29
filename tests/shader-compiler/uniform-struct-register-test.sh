#!/usr/bin/env bash
# A register or a name on a uniform struct reaches its members: `uniform S p : C5;`.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-}}"
[[ -x "$compiler" ]] || { echo 'FAIL: executable compiler required' >&2; exit 1; }
exec "${PYTHON:-python3}" "$here/uniform_struct_register_check.py" "$compiler"
