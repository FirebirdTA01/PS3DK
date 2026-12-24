#!/usr/bin/env bash
# Discard outcomes judged by value: every discard shape's surviving colour
# and every discard outcome is checked against what the SOURCE conditions
# say, with fp_eval running the compiled container.  The six-discard shape
# carries one input per discard, so dropping or inverting any single discard
# fails its own input.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
repo_root="$(cd "$here/../.." && pwd -P)"
python3 "$here/discard_value_check.py" "${1:?compiler required}" "$repo_root/tools/rsx-cg-compiler/tests/shaders"
