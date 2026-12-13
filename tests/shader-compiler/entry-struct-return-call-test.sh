#!/usr/bin/env bash
# An entry point that returns a helper's struct result stores every output.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
exec "${PYTHON:-python3}" "$here/entry_struct_return_call_check.py" "${1:?compiler required}"
