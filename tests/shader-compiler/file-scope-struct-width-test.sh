#!/usr/bin/env bash
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if command -v python3 >/dev/null; then py=python3; else py=python; fi
exec "$py" "$here/file_scope_struct_width_check.py" "${1:?usage: $0 <rsx-cg-compiler>}"
