#!/usr/bin/env bash
set -euo pipefail
COMPILER="${1:?usage: vp-geometric-builtins-test.sh <rsx-cg-compiler>}"
DIR="$(cd "$(dirname "$0")" && pwd)"
exec python3 "$DIR/vp_geometric_builtins_check.py" "$COMPILER"
