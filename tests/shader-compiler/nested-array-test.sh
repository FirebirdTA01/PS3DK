#!/usr/bin/env bash
# Arrays of arrays as inputs and uniforms; see nested_array_check.py.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/nested_array_check.py" "${1:?compiler required}"
