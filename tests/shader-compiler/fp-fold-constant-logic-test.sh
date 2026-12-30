#!/usr/bin/env bash
# && || and ! on a condition the compiler knows: each source against its twin, by bytes and by value.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_fold_constant_logic_check.py" "${1:?compiler required}"
