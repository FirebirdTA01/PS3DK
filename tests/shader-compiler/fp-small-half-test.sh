#!/usr/bin/env bash
# Whole numbers up to 2048 move to half registers when that saves registers.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_small_half_check.py" "${1:?compiler required}"
