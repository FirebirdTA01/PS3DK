#!/usr/bin/env bash
# Unwritten output isReferenced agrees with the established compiler's values.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/unwritten_outputs_check.py" "${1:?compiler required}"
