#!/usr/bin/env bash
# Parameter qualifiers in any order; see parameter_qualifier_check.py.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/parameter_qualifier_check.py" "${1:?compiler required}"
