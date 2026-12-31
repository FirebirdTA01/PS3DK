#!/usr/bin/env bash
# Host tests for the libmstream core and mixer (portable C11): builds
# tests/sdk/libmstream-core-host.c with sdk/libmstream/ms_core.c, ms_mix.c and ms_render.c
# using the host compiler and runs it.  Exit 0 only when every check passes.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
if ! command -v "$CC" > /dev/null 2>&1; then echo "libmstream-core-test: FAIL no host C compiler ($CC)"; exit 1; fi
"$CC" -std=c11 -O1 -Wall -Wextra -Werror -I"$root/tests/sdk/libmstream-host-include" -o "$work/core" \
    "$root/tests/sdk/libmstream-core-host.c" "$root/sdk/libmstream/ms_lock.c" "$root/sdk/libmstream/ms_core.c" "$root/sdk/libmstream/ms_dsp.c" "$root/sdk/libmstream/ms_mix.c" "$root/sdk/libmstream/ms_adpcm.c" "$root/sdk/libmstream/ms_fx_plan.c" "$root/sdk/libmstream/ms_render.c" "$root/sdk/libmstream/ms_fft.c" -lm \
    || { echo "libmstream-core-test: FAIL build"; exit 1; }
"$work/core"
rc=$?
[ "$rc" -eq 0 ] && echo "libmstream-core-test: PASS" || echo "libmstream-core-test: FAIL (rc $rc)"
exit "$rc"
