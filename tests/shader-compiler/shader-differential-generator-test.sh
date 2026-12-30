#!/usr/bin/env bash
# Differential value-based shader compiler generator (fixed-seed CI subset + 15 planted mutants + judge self-tests).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/diffgen/run_diffgen.py" "${1:?compiler required}"
