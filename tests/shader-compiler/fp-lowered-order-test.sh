#!/usr/bin/env bash
# A fragment schedule that keeps more values live than the lowered order loses to it; judged by value and register count.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_lowered_order_check.py" "${1:?compiler required}"
