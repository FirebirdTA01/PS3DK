#!/usr/bin/env bash
# Fragment values are computed where they are used: no operand copy, staging
# temp or separate condition-code write, and -O4 is never worse than -O1.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/fp_copy_forwarding_check.py" "${1:?compiler required}"
