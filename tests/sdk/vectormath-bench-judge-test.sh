#!/usr/bin/env bash
# Host test for hello-vectormath-bench's numeric judges (vmbench_judge.h):
# first/middle/last NaN and +-Inf in either input, Vector3 lanes, particle and
# trig aggregation stickiness, overflow differences, and finite controls.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
src=$root/samples/spu/hello-vectormath-bench/source
out=$(mktemp -d)
trap 'rm -f "$out/judge" "$out/judge.exe"; rmdir "$out" 2>/dev/null || true' EXIT
cc=${CC:-cc}
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -I"$src" -o "$out/judge" "$here/vectormath-bench-judge-test.c" -lm
"$out/judge"
