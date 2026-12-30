#!/usr/bin/env bash
# Fragment container header metadata agrees with decoded microcode, with mutation controls.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_container_header_check.py" "${1:?compiler required}"
