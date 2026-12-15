#!/usr/bin/env bash
# Vertex varying matrix outputs (struct return, out struct, bare out) lower to consecutive row slots, judged by value, paired VP->FP, and container records.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/vp_matrix_output_check.py" "${1:?compiler required}"
