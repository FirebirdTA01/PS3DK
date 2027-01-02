#!/usr/bin/env bash
# Other names of output semantics, and the record of a fragment return value.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/output_semantic_names_check.py" "${1:?compiler required}"
