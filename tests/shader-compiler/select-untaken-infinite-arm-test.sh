#!/usr/bin/env bash
# select-untaken-infinite-arm: a source-level ?: whose arm NOT taken is
# infinite must reach the output as that value, not as the product of an
# arithmetic blend (0 * inf is NaN; a blend of cond*d+b poisons the join).
#
# Judged by value on both sides of the condition, for a float condition with
# a float4 result and for a float4 condition, with the infinite arm as the
# first and as the second arm, plus an arm computed from an input (1.0 / b
# with b = 0).  Every row's inputs take each arm at least once.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
python3 "$here/select_untaken_infinite_arm_check.py" "${1:?compiler required}"
