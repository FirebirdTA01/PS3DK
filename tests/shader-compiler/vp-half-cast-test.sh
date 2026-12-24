#!/usr/bin/env bash
set -euo pipefail
COMPILER="${1:?usage: vp-half-cast-test.sh <rsx-cg-compiler>}"
DIR="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$DIR/vp_half_cast_check.py" "$COMPILER"
