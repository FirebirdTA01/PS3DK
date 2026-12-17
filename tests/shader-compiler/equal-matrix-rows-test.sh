#!/usr/bin/env bash
# mul(M, v) with rows that are the same value takes one dot product for them:
# it can write several lanes.  It took one per row.
#
# Counted per program: the dot products and the lanes they write.  Controls:
# rows that differ in value, in swizzle or in sign keep their own.
# usage: equal-matrix-rows-test.sh <rsx-cg-compiler>
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
python3 "$here/equal_matrix_rows_check.py" "$1"
