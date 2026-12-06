#!/usr/bin/env bash
# hello-ppu-gcm-fp16-helpers' SPU group finish (spu_finish.h) on the host:
# a clean exit, a nonzero thread exit status, a failed exit-status query, a
# wrong join cause, a failed join recovered by terminate + join (released only
# then), and failed terminate / second join (nothing released); exact call order.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
src=$root/samples/gcm/hello-ppu-gcm-fp16-helpers/source
out=$(mktemp -d)
trap 'rm -f "$out/mock" "$out/mock.exe"; rmdir "$out" 2>/dev/null || true' EXIT
cc=${CC:-cc}
"$cc" -std=c11 -O2 -Wall -Wextra -Werror -I"$src" -o "$out/mock" "$here/gcm-fp16-sample-spu-mock.c"
"$out/mock"
