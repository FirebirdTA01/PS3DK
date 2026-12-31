#!/usr/bin/env bash
# Count calls in a private copy so a correct but unshared rendering fails too.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
src="$root/sdk/libmstream"
cp "$src"/{ms_*.h,ms_render.c,ms_fx_render.c} "$work"
sed -i '/^static inline float resample(/,+1 { /^{$/a\
    extern unsigned sample_reads; sample_reads++;
}' "$work/ms_resample.h"
grep -q 'sample_reads++' "$work/ms_resample.h"
"${CC:-cc}" -std=c11 -ffp-contract=off -Wall -Wextra -Werror -O1 -g \
    -fsanitize=address,undefined -fno-sanitize-recover=all -DMS_FX_WORKER \
    -I"$work" "$root/tests/sdk/libmstream-pair-host.c" "$work/ms_render.c" "$work/ms_fx_render.c" \
    "$src/ms_fft.c" "$src/ms_adpcm.c" -lm -o "$work/test"
"$work/test"
