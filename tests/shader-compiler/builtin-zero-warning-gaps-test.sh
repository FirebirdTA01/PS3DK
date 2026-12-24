#!/usr/bin/env bash
set -euo pipefail
COMPILER="${1:?usage: builtin-zero-warning-gaps-test.sh <rsx-cg-compiler>}"
DIR="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$DIR/builtin_zero_warning_gaps_check.py" "$COMPILER"
