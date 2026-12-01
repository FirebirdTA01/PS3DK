#!/usr/bin/env bash
# isnan, isinf and isfinite compile and give their definitions' values, scalar and vector.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/isfinite_check.py" "${1:?compiler required}"
