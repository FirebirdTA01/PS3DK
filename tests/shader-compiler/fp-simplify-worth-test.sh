#!/usr/bin/env bash
# Operations that do nothing go from the default build when that is worth it.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_simplify_worth_check.py" "${1:?compiler required}"
