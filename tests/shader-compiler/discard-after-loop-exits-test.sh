#!/usr/bin/env bash
# A discard below (and inside) a loop with both a break and a continue, by value.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/discard_after_loop_exits_check.py" "${1:?compiler required}"
