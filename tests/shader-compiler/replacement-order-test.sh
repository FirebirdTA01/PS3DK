#!/usr/bin/env bash
# The simplification applies its replacements in one fixed order on every host.
set -euo pipefail
here="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)"
ir="$here/../../tools/rsx-cg-compiler/src/cg_frontend/ir"
work="$(mktemp -d)"
trap 'rm -r "$work"' EXIT
run() {
    "${CXX:-c++}" -std=c++17 -O2 -Wall -Werror -I "$1" \
        "$here/replacement_order_check.cpp" -o "$work/check" || return 2
    "$work/check"
}
run "$ir"

# The check must see another order: a new group at the back instead of the front.
mkdir "$work/ir"
sed 's/m_groups\.push_back({id});/m_groups.insert(m_groups.begin(), {id});/' "$ir/replacement_order.h" > "$work/ir/replacement_order.h"
cmp -s "$ir/replacement_order.h" "$work/ir/replacement_order.h" && { echo "replacement-order: the control changes nothing"; exit 1; }
rc=0; run "$work/ir" > /dev/null || rc=$?
[ "$rc" -eq 1 ] || { echo "replacement-order: another order passes (status $rc)"; exit 1; }
echo "replacement-order: PASS"
