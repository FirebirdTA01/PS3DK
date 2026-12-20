#!/usr/bin/env bash
# A member read directly off a struct-returning helper's result (shape B).
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/struct_member_off_call_check.py" "${1:?compiler required}"
