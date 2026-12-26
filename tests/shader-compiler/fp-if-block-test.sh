#!/usr/bin/env bash
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
if command -v python3 >/dev/null; then py=python3; else py=python; fi
compiler="${1:?usage: $0 <rsx-cg-compiler>}"
"$py" "$here/fp_eval.py"      # the evaluator checks itself first
exec "$py" "$here/fp_if_block_check.py" "$compiler"
