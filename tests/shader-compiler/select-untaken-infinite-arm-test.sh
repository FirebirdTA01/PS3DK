#!/usr/bin/env bash
# select-untaken-infinite-arm: a source-level ?: whose arm NOT taken is
# infinite must reach the output as that value, not as the product of an
# arithmetic blend (0 * inf is NaN; a blend of cond*d+b poisons the join).
#
# The rows are listed in select_untaken_infinite_arm_check.py.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/select_untaken_infinite_arm_check.py" "${1:?compiler required}"
