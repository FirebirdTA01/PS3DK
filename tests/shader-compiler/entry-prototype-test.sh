#!/usr/bin/env bash
# A prototype of the entry function is accepted; see entry_prototype_check.py.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/entry_prototype_check.py" "${1:?compiler required}"
