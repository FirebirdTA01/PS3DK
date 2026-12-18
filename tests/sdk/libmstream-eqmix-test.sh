#!/usr/bin/env bash
# The equaliser in the libmstream mixer, on the host: the block filter against its
# definition, whole streams against measured samples, and controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-eqmix-test
src=$root/sdk/libmstream
build() {   # build SOURCE_DIR OUTPUT_PREFIX
    "$CC" -std=gnu11 -O2 -Wall -Wextra -Werror -I"$1" -o "$2-fft" "$root/tests/sdk/libmstream-fft-host.c" "$1/ms_fft.c" -lm &&
    "$CC" -std=gnu11 -O2 -Wall -Wextra -Werror -I"$1" -o "$2-mix" "$root/tests/sdk/libmstream-eqmix-host.c" \
        "$1/ms_core.c" "$1/ms_mix.c" "$1/ms_render.c" "$1/ms_fft.c" -lm
}
status=0
build "$src" "$work/good" || { echo "$name: FAIL build"; exit 1; }
"$work/good-fft" || { echo "$name: FAIL filter test"; status=1; }
"$work/good-mix" || { echo "$name: FAIL mixer test"; status=1; }

# which program must fail, file, sed expression
controls=(
    'fft ms_fft.c s/k <= N \/ 2 ? k : N - k/k < N \/ 2 ? k : N - k - 1/'
    'fft ms_fft.c s/: 0.0f;$/: bands[511] * (1.0f \/ (float)N);/'
    'fft ms_fft.c s/wi = -tw_im/wi = tw_im/'
    'fft ms_fft.c s/6.28318531f/6.2831f/'
    'mix ms_fft.c s/0.5f - 0.46f \* c/0.5f - 0.5f * c/'
    'mix ms_render.c s/kept\[n \* MS_CHANNELS + sp\] += blocks/(void)kept; out[n * MS_CHANNELS + sp] += 0.0f * blocks/'
    'mix ms_mix.c s/ || eq_now || !same);/ || !same);/'
    'mix ms_core.c s/\tms_render_reset();//'
    'mix ms_mix.c s/!sounded || st->eq_playing || !same/!sounded || !same/'
    'mix ms_mix.c s/sounded \&\& !st->eq_playing \&\& /sounded \&\& /'
    'mix ms_mix.c s/st->fade_in = !audible;/st->fade_in = 0;/'
    'mix ms_mix.c s/ms_stream_effective_dry(st, sys/if (!st->dry_known) &/'
    'mix ms_mix.c s/memcpy(v->dry, now || !st->dry_known ? dry : st->dry_played/memcpy(v->dry, dry/'
    'mix ms_mix.c s/if (pause_fade \&\& !stopping) continue;/if (pause_fade) continue;/'
    'mix ms_mix.c s/eq_now ? frames + MS_EQ_LOOKAHEAD : frames/frames/'
    'mix ms_voice.h s/(132u \* 1024u)/(128u * 1024u)/'
)
# the old order: the stop request was taken before the stream was known to fit
controls+=('mix ms_mix.c /No room: continue/i\		if (stopping) st->stop_pending = 0;')
n=0
for c in "${controls[@]}"; do
    n=$((n + 1))
    read -r which file edit <<< "$c"
    d=$work/c$n; mkdir "$d"; cp "$src"/*.[ch] "$d/"
    sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$src/$file"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    if ! build "$d" "$work/c$n-bin" 2> "$work/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$work/err")"; status=1; continue; fi
    "$work/c$n-bin-$which" > "$work/log" 2>&1; rc=$?
    if [ "$rc" -eq 1 ]; then echo "$name: ok control $n caught ($(grep -c '^FAIL' "$work/log") failing checks)"
    else echo "$name: FAIL control $n not caught (exit $rc)"; status=1; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
