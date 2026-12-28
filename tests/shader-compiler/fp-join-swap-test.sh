#!/usr/bin/env bash
# Equal operations on single lanes join when their operands are the other way round, or when both write one lane.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_join_swap_check.py" "${1:?compiler required}"
