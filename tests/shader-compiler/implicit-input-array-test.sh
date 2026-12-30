#!/usr/bin/env bash
# Entry input arrays without a semantic; see implicit_input_array_check.py.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/implicit_input_array_check.py" "${1:?compiler required}"
