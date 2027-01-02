#!/usr/bin/env bash
# The out parameters of a helper function are not shader outputs.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/helper_output_semantics_check.py" "${1:?compiler required}"
