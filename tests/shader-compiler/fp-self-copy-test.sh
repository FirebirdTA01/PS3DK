#!/usr/bin/env bash
# Fragment programs carry no register self-copies; lerp rows judged by value and shape.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/fp_self_copy_check.py" "${1:?compiler required}"
# The same with the step that takes out copies left out: it must not have
# changed which build the register step keeps.  The order for few registers is
# left out with it: it gives a value the register it is copied to, and taking
# out that copy is the work of the step that is switched off here.
RSX_FP_COPIES=0 RSX_FP_FEW_LIVE_SMALL=0 python3 "$here/fp_self_copy_check.py" "${1:?compiler required}"
