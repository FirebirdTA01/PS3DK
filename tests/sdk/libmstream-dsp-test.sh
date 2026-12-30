#!/usr/bin/env bash
# Host tests of libmstream's effect loader (ms_dsp.c) and of the effect calls (ms_dsp_api.c),
# with a control for every rule they check.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
CC=${CC:-gcc}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
name=libmstream-dsp-test
lib=$root/sdk/libmstream
san="-std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all"
# build <host test> <output> <ms_dsp.c> <ms_dsp_api.c> <ms_core.c>
build() {
    if [ "$1" = dsp ]; then "$CC" $san -I"$lib" "$3" "$root/tests/sdk/libmstream-dsp-host.c" -o "$2"
    else "$CC" $san -I"$lib" -I"$root/tests/sdk/libmstream-host-include" -idirafter "$root/sdk/include" "$3" "$4" "$5" "$lib/ms_lock.c" \
        "$lib/ms_render.c" "$lib/ms_fft.c" "$root/tests/sdk/libmstream-dspapi-host.c" -lm -o "$2"; fi
}
status=0
for t in dsp dspapi; do
    build $t "$work/$t" "$lib/ms_dsp.c" "$lib/ms_dsp_api.c" "$lib/ms_core.c" || { echo "$name: FAIL build of $t"; exit 1; }
    timeout 20 "$work/$t" || { echo "$name: FAIL host test $t"; exit 1; }
done
controls=(
    'dsp ms_dsp.c s/if (!p->effects\[i\].used) return/return/'
    'dsp ms_dsp.c s/ + 16u + 127u) / + 16u + 128u) /'
    'dsp ms_dsp.c s/ + 16u + 127u) / + 127u) /'
    'dsp ms_dsp.c s/size > MS_DSP_PAGE_BYTES - p->used/size > MS_DSP_PAGE_BYTES/'
    'dsp ms_dsp.c s/size > MS_DSP_PAGE_BYTES - p->used/size >= MS_DSP_PAGE_BYTES - p->used/'
    'dsp ms_dsp.c s/		handle = 0;/		handle = 1;/'
    'dsp ms_dsp.c s/	} else if (ms_dsp_find(d, handle, 0)) {/	} else if (0) {/'
    'dsp ms_dsp.c s/page < MS_DSP_ANY || //'
    'dsp ms_dsp.c s/ || page >= d->count) return MS_DSP_ERR_INVAL;$/) return MS_DSP_ERR_INVAL;/'
    'dsp ms_dsp.c s/!image || //'
    'dsp ms_dsp.c s/	p->epoch++;/	;/'
    'dsp ms_dsp.c s/	memset(p->effects, 0, sizeof p->effects);//'
    'dsp ms_dsp.c s/	memset(p->image, 0, MS_DSP_PAGE_BYTES);//'
    'dsp ms_dsp.c s/	p->used = 0;//'
    'dsp ms_dsp.c s/ || be16(elf + 18) != EM_SPU//'
    'dsp ms_dsp.c s/ || be16(elf + 42) < 32//'
    'dsp ms_dsp.c s/in_file > in_memory || //'
    'dsp ms_dsp.c s/ || in_memory > 0x40000u - at//'
    'dsp ms_dsp.c s/	if (entry >= size) return MS_DSP_ERR_IMAGE;//'
    'dsp ms_dsp.c s/	if (hi == 0) return -1;//'
    'dsp ms_dsp.c s/be32(ph) != PT_LOAD || //'
    'dsp ms_dsp.c s/p->used + entry, p->used/entry, p->used/'
    'dsp ms_dsp.c s/at - \*low/at/'
    'dsp ms_dsp.c s/at + in_memory > hi) hi = at + in_memory/at + in_file > hi) hi = at + in_file/'
    'dspapi ms_core.c s/, 128) - (size_t)(uintptr_t)memory;/, 16) - (size_t)(uintptr_t)memory;/'
    'dspapi ms_core.c s/sizeof(ms_slot) \* slots;/sizeof(ms_slot) * (slots - 8);/'
    'dspapi ms_core.c s/handle = MS_DSP_OFF;$/handle = 0;/'
    'dspapi ms_core.c s/for (int n = 0; n < MS_DSP_SLOTS; n++) ms_stream_slots(sys, i)\[n\].handle = MS_DSP_OFF;//'
    'dspapi ms_core.c s/ms_stream_slots(sys, i)\[n\].handle = MS_DSP_OFF;/memset(\&ms_stream_slots(sys, i)[n], 0xff, 256);/'
    'dspapi ms_core.c s/(char)(1 << n)/(char)(2 << n)/'
    'dspapi ms_dsp_api.c s/n > ms_sys.config.subs/n > ms_sys.config.subs + 1/'
    'dspapi ms_dsp_api.c s/n >= ms_sys.config.streams/n > ms_sys.config.streams/'
    'dspapi ms_dsp_api.c s/if (n < 0 || /if (/'
    'dspapi ms_dsp_api.c s/ || slot < 0 || slot >= MS_DSP_SLOTS//'
    'dspapi ms_dsp_api.c s/if (bypass != CELL_MS_NOTBYPASSED)/if (bypass == CELL_MS_NOTBYPASSED)/'
    'dspapi ms_dsp_api.c s/	s->flags |= MS_SLOT_START | MS_SLOT_BYPASS;/	s->flags |= MS_SLOT_BYPASS;/'
    'dspapi ms_dsp_api.c s/	s->flags |= MS_SLOT_START | MS_SLOT_BYPASS;/	s->flags |= MS_SLOT_START;/'
    'dspapi ms_dsp_api.c s/	s->handle = dspHandle;/	if (s->handle == dspHandle) return;\n&/'
    'dspapi ms_dsp_api.c s/if (!(chNo \& CELL_MS_BUS_FLAG) || /if (/'
    'dspapi ms_dsp_api.c s/(int)slot\]\[which\]/(int)slot][0]/'
    'dspapi ms_dsp_api.c s/ \* MS_DSP_SLOTS + (int)slot\]/ + (int)slot]/'
    'dspapi ms_dsp_api.c s/(unsigned char)m/m/'
    'dspapi ms_dsp_api.c s/	if (rc != 0) return load_error(rc);.*/	if (rc != 0) { user->handle = -1; return load_error(rc); }/'
    'dspapi ms_dsp_api.c s/	if (!user) return fail(CELL_MS_ERROR_INVAL);//'
    'dspapi ms_dsp_api.c s/rc == MS_DSP_ERR_FULL ? CELL_MS_ERROR_RESOURCEUNAVAIL :/0 ? 0 :/'
)
one() {
    local n=$1 t f c a; read -r t f c <<< "$2"
    mkdir -p "$work/c$n"; cp "$lib/ms_dsp.c" "$lib/ms_dsp_api.c" "$lib/ms_core.c" "$work/c$n/"
    sed -i "$c" "$work/c$n/$f"; a="$work/c$n"
    if cmp -s "$a/$f" "$lib/$f"; then echo "$name: FAIL control $n changed nothing"; return; fi
    if ! build "$t" "$a/test" "$a/ms_dsp.c" "$a/ms_dsp_api.c" "$a/ms_core.c" 2> "$a/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$a/err")"; return; fi
    timeout 20 "$a/test" > "$a/log" 2>&1; local rc=$?
    if [ "$rc" -ne 0 ] && [ "$rc" -ne 124 ]; then echo "$name: ok control $n caught"; else echo "$name: FAIL control $n not caught (exit $rc)"; fi
}
for i in "${!controls[@]}"; do one "$((i + 1))" "${controls[$i]}" > "$work/out$((i + 1))" & done
wait
for i in "${!controls[@]}"; do cat "$work/out$((i + 1))"; grep -q ': ok' "$work/out$((i + 1))" || status=1; done
[ "$status" -eq 0 ] && echo "$name: PASS (${#controls[@]} controls)" || echo "$name: FAIL"
exit "$status"
