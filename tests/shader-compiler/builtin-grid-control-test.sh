#!/usr/bin/env bash
# Self-controls for tools/builtin-grid/sweep.py against real + planted mutant wrappers.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "$here/../.." && pwd)"
python3 "$repo_root/tools/builtin-grid/control.py" "${1:?compiler required}"
