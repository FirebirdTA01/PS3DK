#!/usr/bin/env bash
# Host test of libmstream's effect loader, with a control for every rule it checks.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
CC=${CC:-gcc}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
name=libmstream-dsp-test
lib=$root/sdk/libmstream
build() { "$CC" -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$lib" "$1" "$root/tests/sdk/libmstream-dsp-host.c" -o "$2"; }
status=0
build "$lib/ms_dsp.c" "$work/good" || { echo "$name: FAIL build"; exit 1; }
timeout 20 "$work/good" || { echo "$name: FAIL host test"; exit 1; }
controls=(
    's/if (!p->effects\[i\].used) return/return/'
    's/ + 16u + 127u) / + 16u + 128u) /'
    's/ + 16u + 127u) / + 127u) /'
    's/size > MS_DSP_PAGE_BYTES - p->used/size > MS_DSP_PAGE_BYTES/'
    's/size > MS_DSP_PAGE_BYTES - p->used/size >= MS_DSP_PAGE_BYTES - p->used/'
    's/		handle = 0;/		handle = 1;/'
    's/	} else if (ms_dsp_find(d, handle, 0)) {/	} else if (0) {/'
    's/page < MS_DSP_ANY || //'
    's/ || page >= d->count) return MS_DSP_ERR_INVAL;$/) return MS_DSP_ERR_INVAL;/'
    's/!image || //'
    's/	p->version++;/	;/'
    's/	memset(p->effects, 0, sizeof p->effects);//'
    's/	memset(p->image, 0, MS_DSP_PAGE_BYTES);//'
    's/	p->used = 0;//'
    's/ || be16(elf + 18) != EM_SPU//'
    's/ || be16(elf + 42) < 32//'
    's/in_file > in_memory || //'
    's/ || in_memory > 0x40000u - at//'
    's/	if (entry >= size) return MS_DSP_ERR_IMAGE;//'
    's/	if (hi == 0) return -1;//'
    's/be32(ph) != PT_LOAD || //'
    's/p->used + entry, p->used/entry, p->used/'
    's/at - \*low/at/'
    's/at + in_memory > hi) hi = at + in_memory/at + in_file > hi) hi = at + in_file/'
)
one() {
    local n=$1 c=$2
    sed "$c" "$lib/ms_dsp.c" > "$work/c$n.c"
    if cmp -s "$work/c$n.c" "$lib/ms_dsp.c"; then echo "$name: FAIL control $n changed nothing"; return; fi
    if ! build "$work/c$n.c" "$work/c$n" 2> "$work/err$n"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$work/err$n")"; return; fi
    timeout 20 "$work/c$n" > "$work/log$n" 2>&1; local rc=$?
    if [ "$rc" -ne 0 ] && [ "$rc" -ne 124 ]; then echo "$name: ok control $n caught"; else echo "$name: FAIL control $n not caught (exit $rc)"; fi
}
for i in "${!controls[@]}"; do one "$((i + 1))" "${controls[$i]}" > "$work/out$((i + 1))" & done
wait
for i in "${!controls[@]}"; do cat "$work/out$((i + 1))"; grep -q ': ok' "$work/out$((i + 1))" || status=1; done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
