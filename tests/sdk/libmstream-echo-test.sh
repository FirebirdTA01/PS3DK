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
build() { "$CC" $san -D__SPU__ -I"$root/sdk/include-spu" -o "$2" "$root/tests/sdk/libmstream-echo-host.c" "$1" -lm; }
build "$eff/echo.c" "$work/echo" || { echo "$name: FAIL build"; exit 1; }
timeout 30 "$work/echo" || { echo "$name: FAIL host test"; exit 1; }
status=0 n=0
# a whole block at a time, a ring that is too short, no time kept between blocks, the end at the first
# quiet block, no end, and an init that leaves the old sound or the old count
for c in 's|pos + CELL_MS_EFFECT_BLOCK / 2|pos + CELL_MS_EFFECT_BLOCK|' 's|(DELAY + CELL_MS_EFFECT_BLOCK) |(DELAY + 256) |' \
    's|^\tpos = (pos + .*$||' 's|return quiet < DELAY;|return quiet == 0;|' 's|return quiet < DELAY;|return 1;|' \
    's|^\tfor (int i = 0; i < SIZE; i++) ring\[i\] = 0.0f;$||' 's|^\tquiet = DELAY; .*$||'; do
    n=$((n + 1))
    sed "$c" "$eff/echo.c" > "$work/c$n.c"
    if cmp -s "$work/c$n.c" "$eff/echo.c"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    build "$work/c$n.c" "$work/c$n" || { echo "$name: FAIL control $n does not build"; status=1; continue; }
    timeout 30 "$work/c$n" > "$work/c$n.log" 2>&1; rc=$?
    if [ $rc -ne 1 ] || ! grep -q '^FAIL line' "$work/c$n.log"; then echo "$name: FAIL control $n not caught (exit $rc)"; status=1
    else echo "$name: ok control $n caught"; fi
done
[ $status -eq 0 ] && echo "$name: PASS"
exit $status
