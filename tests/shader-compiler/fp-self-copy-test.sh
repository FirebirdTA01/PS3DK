#!/usr/bin/env bash
# Fragment programs carry no register self-copies; lerp rows judged by value and shape.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_self_copy_check.py" "${1:?compiler required}"
# The same with the step that takes out copies left out: it must not have
# changed which build the register step keeps.
RSX_FP_COPIES=0 python3 "$here/fp_self_copy_check.py" "${1:?compiler required}"
