#!/usr/bin/env bash
# Equal operations on single lanes of a fragment program join into one instruction.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_join_lanes_check.py" "${1:?compiler required}"
