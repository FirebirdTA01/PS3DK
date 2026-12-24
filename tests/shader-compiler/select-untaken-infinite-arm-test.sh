#!/usr/bin/env bash
# A ?: returns the selected value even when the other arm is infinite.  A blend
# (cond * d + b) would give a NaN there, because 0 * inf is NaN.
# The rows are listed in select_untaken_infinite_arm_check.py.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/select_untaken_infinite_arm_check.py" "${1:?compiler required}"
