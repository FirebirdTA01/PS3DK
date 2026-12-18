#!/usr/bin/env bash
# Host test of the sample's echo effect (samples/audio/hello-mstream-effects/source/echo.c):
# one impulse through overlapping blocks must come back as exactly one echo per
# delay, at half, then a quarter of the height.  The effect is a plain C file with
# no SPU intrinsics, so the host compiler runs it as-is with -D__SPU__ to satisfy
# the header's guard.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-echo-test
eff=$root/samples/audio/hello-mstream-effects/source
# The effect header guards with #ifndef __SPU__ #error, so -D__SPU__ opens it;
# the header is plain C (no SPU intrinsics), so the host compiler runs it.
san="-std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
# shellcheck disable=SC2086
"$CC" $san -D__SPU__ -I"$root/sdk/include-spu" -o "$work/echo" \
    "$root/tests/sdk/libmstream-echo-host.c" "$eff/echo.c" -lm || { echo "$name: FAIL build"; exit 1; }
timeout 30 "$work/echo" || { echo "$name: FAIL host test"; exit 1; }
echo "$name: PASS"
