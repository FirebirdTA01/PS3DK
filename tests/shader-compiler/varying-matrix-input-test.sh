#!/usr/bin/env bash
# Varying matrix inputs (struct and bare, FP and VP) lower to consecutive row slots, judged by value and records.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/varying_matrix_input_check.py" "${1:?compiler required}"
