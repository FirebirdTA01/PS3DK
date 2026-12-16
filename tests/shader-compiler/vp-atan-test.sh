#!/usr/bin/env bash
set -euo pipefail
COMPILER="${1:?usage: vp-atan-test.sh <rsx-cg-compiler>}"
DIR="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$DIR/vp_atan_check.py" "$COMPILER"
