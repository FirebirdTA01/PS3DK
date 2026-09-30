#!/usr/bin/env bash
# librt fstat EOVERFLOW regression test.
#
# Compiles the REAL runtime/lv2/librt/fstat.c against a fixture (this dir
# first on the include path) that pins off_t to 32 bits, so the >2 GiB
# overflow the PPU POSIX stat()/fstat() should EOVERFLOW on is reproducible
# on a plain host cc.  Runs three cases: 3 GiB (must EOVERFLOW), INT32_MAX
# (must succeed, largest representable), and 1 MiB (positive control).
#
# Usage: tests/regression/st_size-eoverflow/run.sh
set -euo pipefail

root=$(cd "$(dirname "$0")/../../.." && pwd -P)
fixture=$root/tests/regression/st_size-eoverflow
real_fstat=${FSTAT_SOURCE:-$root/runtime/lv2/librt/fstat.c}

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

cc=${CC:-cc}

"$cc" -std=c11 -O2 -Wall -Wextra -Werror -Wno-unused-function \
    -I"$fixture" -I"$root/sdk/include" \
    "-DST_size_SOURCE=\"$real_fstat\"" \
    "$fixture/test.c" -o "$work/st_size-eoverflow"

echo "--- running (fails on an unfixed fstat.c; passes when fstat returns EOVERFLOW) ---"
"$work/st_size-eoverflow"
