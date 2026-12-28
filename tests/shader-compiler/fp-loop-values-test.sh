#!/usr/bin/env bash
# Fragment loops with writes under a test: six programs judged by value.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_loop_values_check.py" "${1:?compiler required}"
