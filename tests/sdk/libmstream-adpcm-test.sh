#!/usr/bin/env bash
# CELL_MS_ADPCM (VAG) streams in libmstream on the host: the decoder against the measured rule in
# exact arithmetic, and whole streams through the mixer against the same sound as 16-bit PCM.
# Built with the address and undefined-behaviour sanitizers, and again with optimisation and joined
# multiply-and-add.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-adpcm-test
lib=$root/sdk/libmstream
command -v "$CC" > /dev/null 2>&1 || { echo "$name: FAIL no host C compiler ($CC)"; exit 1; }
host=$root/tests/sdk/libmstream-adpcm-host.c
fake=$root/tests/sdk/libmstream-worker
parts=(ms_api ms_core ms_dsp ms_mix ms_fx_plan ms_fx_render ms_render ms_fft ms_adpcm worker plain effects host)
one() {   # one SOURCE_DIR PART OUTPUT FLAGS...: one object
    local dir=$1 part=$2 out=$3 src=$1/$2.c; shift 3
    case $part in
        host) src=$host ;;
        ms_fft) set -- "$@" -DMS_FX_WORKER ;;   # has the effects' transforms as well then
        worker) src=$fake/worker.c ;;
        plain) src=$dir/spu/ms_worker.c; set -- "$@" -Dmain=ms_plain_worker ;;
        effects) src=$dir/spu/ms_worker.c; set -- "$@" -Dmain=ms_effects_worker -DMS_FX_WORKER ;;
    esac
    "$CC" -std=gnu11 -g -Wall -Wextra -Werror "$@" -I"$dir" -I"$fake" -I"$root/tests/sdk/libmstream-host-include" \
        -idirafter "$root/sdk/include" -c "$src" -o "$out"
}
build() {   # build SOURCE_DIR OUTPUT FLAGS...: all objects in OUTPUT.d, and the program
    local dir=$1 out=$2 p; shift 2
    mkdir -p "$out.d"
    for p in "${parts[@]}"; do one "$dir" "$p" "$out.d/$p.o" "$@" || return 1; done
    "$CC" "$@" "$out".d/*.o -lm -o "$out"
}
san=(-O1 -fsanitize=address,undefined -fno-sanitize-recover=all)
fused=(-O3 -ffp-contract=fast)
case $(uname -m) in x86_64) grep -qw fma /proc/cpuinfo 2> /dev/null && fused+=(-mfma) ;; esac
build "$lib" "$work/san" "${san[@]}" || { echo "$name: FAIL build"; exit 1; }
for who in renderer worker effects; do   # the renderer alone, the SPU worker, the SPU worker with effects
    echo "$name: $who"
    [ "$who" = renderer ] && who=
    timeout 120 "$work/san" $who || { echo "$name: FAIL host test ($who)"; exit 1; }
done
build "$lib" "$work/fused" "${fused[@]}" || { echo "$name: FAIL build with joined operations"; exit 1; }
timeout 120 "$work/fused" > "$work/fused.log" 2>&1 || { echo "$name: FAIL with joined operations"; tail -c 1500 "$work/fused.log"; exit 1; }
echo "$name: ok ${fused[*]}"
both() {   # both SOURCE_DIR OUTPUT: the SPU half against the other one
    local d=$root/tests/sdk/libmstream-adpcm-spu f=(-std=gnu11 -g -Wall -Wextra -Werror "${san[@]}")
    "$CC" "${f[@]}" -U__SPU__ -I"$1" -c "$1/ms_adpcm.c" -o "$2-ppu.o" &&
        "$CC" "${f[@]}" -D__SPU__ -D__ps3dk_ms_adpcm_decode=spu_ms_adpcm_decode -D__ps3dk_ms_adpcm_batch=spu_ms_adpcm_batch \
            -I"$1" -I"$d" -c "$1/ms_adpcm.c" -o "$2-spu.o" &&
        "$CC" "${f[@]}" -I"$1" "$d/compare.c" "$2-ppu.o" "$2-spu.o" -o "$2"
}
both "$lib" "$work/both" || { echo "$name: FAIL build of the SPU half"; exit 1; }
timeout 120 "$work/both" || { echo "$name: FAIL SPU and PPU"; exit 1; }

# deliberate breaks: FILE|sed script|what must fail (a part of the message)
status=0; n=0
controls=(
    'ms_adpcm.c|s/i \& 1 ? 4 : 0) \& 15/i \& 1 ? 0 : 4) \& 15/|decoder: 30'
    'ms_adpcm.c|s/lost = (b \&.*/lost = 0;/|decoder: a loud sample'
    'ms_adpcm.c|s/-whole - ((m .*!= 0) : whole/-whole : whole/|decoder: 30'
    'ms_adpcm.c|s/b\[0\] >> 4 < 5 ? b\[0\] >> 4 : 0/(b[0] >> 4) % 5/|decoder: 30'
    'ms_adpcm.c|s/if (g == keep) { back\[0\] = h1/if (g == keep + 1) { back[0] = h1/|decoder: all 256'
    'ms_adpcm.c|s/, length = count_of(lead)/, length = 28/|a block that is cut off'
    'ms_mix.c|s/memcpy(st->adpcm_hist, r->next, sizeof st->adpcm_hist)/(void)0/|one buffer at 48000'
    'ms_mix.c|s/if (st->adpcm_state == r->state)/if (1)/|SetFirstRead under way'
    'ms_mix.c|s/^\t\t\tms_adpcm_batch(voices, n, staging);/(void)0;/|a failed batch'
    'ms_mix.c|s/|| chain || adpcm;/|| chain;/|goes on while the stream is muted'
    'ms_mix.c|s/base->phase += st->adpcm_at << 16;//|one buffer at 48000'
    'ms_mix.c|s/there = left < unit ? left : unit/there = data ? unit : 0/|AddressSanitizer'
    'ms_mix.c|s/blocks->keep = keep;/blocks->keep = keep + 1u;/|one buffer at 48000'
    'ms_mix.c|s/ > MS_ADPCM_MAX_PITCH ? MS_ADPCM_MAX_PITCH//;s/adpcm \&\& st->pitch : st->pitch/st->pitch/|150000 Hz'
    'ms_core.c|s/if (st->adpcm_at < n) break;/if (st->adpcm_at + 1u < n) break;/|one buffer at 22050'
    'ms_core.c|s/^\tst->adpcm_state++;//|SetFirstRead under way'
    'ms_core.c|s/st->adpcm_state = state + 1u;//|Close, Open and SetInfo under way'
    'ms_core.c|s/^\tmemset(st->adpcm_hist, 0, .*//|empty after Play at the end'
    'ms_core.c|s/if (!(st->status \& MS_ST_ON)) { ms_adpcm_reset(st);/ms_adpcm_reset(st); if (!(st->status \& MS_ST_ON)) {/|kept over Play in the middle'
    'ms_core.c|s/^\tst->offset = 0;$/&  memset(st->adpcm_hist, 0, sizeof st->adpcm_hist); st->adpcm_state++;/|kept from buffer to buffer'
    'ms_core.c|s/if (++empty > 2) st->size\[1\] = 0;.*/++empty;/|HANG'
    'ms_api.c|s/data->initialOffset < 0 ||/0 ||/|initialOffset below 0'
    'ms_mix.c|s/at += there;/at += unit;/|AddressSanitizer'
    'ms_core.c|s/st->offset += left < unit ? left : unit;/st->offset += unit;/|AddressSanitizer'
    'ms_api.c|s/ >= data->FirstBufferSize/ > data->FirstBufferSize/|what is refused'
    'ms_api.c|s/data->numChannels > MS_ADPCM_CHANNELS/0/|what is refused'
)
for c in "${controls[@]}"; do
    n=$((n + 1)); file=${c%%|*}; want=${c##*|}; edit=${c#*|}; edit=${edit%|*}
    d=$work/c$n; mkdir "$d"; cp "$lib"/*.[ch] "$d/"; sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$lib/$file"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    part=${file%.c}   # only this one is compiled again; the breaks are never in a header
    if ! { one "$d" "$part" "$d/$part.o" "${san[@]}" -Wno-unused &&
           "$CC" "${san[@]}" $(printf "$work/san.d/%s.o\n" "${parts[@]}" | grep -v "/$part\.o$") "$d/$part.o" -lm -o "$d/test"; } 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(grep -m1 error "$d/err")"; status=1; continue; fi
    timeout 20 "$d/test" > "$d/log" 2>&1; rc=$?
    if [ "$want" = HANG ]; then [ "$rc" -eq 124 ]; else [ "$rc" -ne 0 ] && grep "FAIL\|ERROR\|runtime error" "$d/log" | grep -q "$want"; fi
    if [ $? -eq 0 ]; then echo "$name: ok control $n caught ($want)"
    else echo "$name: FAIL control $n not caught as expected ($want, exit $rc): $(grep FAIL "$d/log" | head -3 | tr '\n' ';')"; status=1; fi
done
# breaks of the workers: FILE|sed script|who|what must fail
workers=(
    'spu/ms_worker.c|s/^void ms_fx_put(\(.*\) dma_wait(); }/void ms_fx_put(\1 }/|effects|as PCM'
    'spu/ms_worker.c|s/^\t\t\t\tdma(1, stage + MS_ADPCM_AT.*/\t\t\t\t(void)0;/|worker|own history'
    'spu/ms_worker.c|s/mfc_putf(&done/mfc_put(\&done/|worker|after the completion'
    'spu/ms_worker.c|s/^void ms_fx_get(\(.*\) dma_wait(); }/void ms_fx_get(\1 }/|effects|AddressSanitizer'
    'ms_fx_render.c|s/^\t\tms_fx_put(here, .*//|effects|own history'
    'ms_fx_render.c|s/- pcm + 15u) \& ~15u/- pcm + 31u) \& ~15u/|effects|outside the results'
    'ms_fx_render.c|s/if (!v->adpcm || (i /if (!v->adpcm || !v->in_frames || (i /|effects|own history'
    'ms_fx_render.c|s/(i \&\& v->adpcm == voices\[i - 1\].adpcm)/i/|effects|own history'
)
for c in "${workers[@]}"; do
    n=$((n + 1)); file=${c%%|*}; want=${c##*|}; edit=${c#*|}; edit=${edit%|*}; who=${edit##*|}; edit=${edit%|*}
    d=$work/c$n; mkdir -p "$d/spu"; cp "$lib"/*.[ch] "$d/"; cp "$lib"/spu/*.c "$d/spu/"; sed -i "$edit" "$d/$file"
    if cmp -s "$d/$file" "$lib/$file"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    part=$(basename "$file" .c); [ "$part" = ms_worker ] && { part=plain; [ "$who" = effects ] && part=effects; }
    if ! { one "$d" "$part" "$d/$part.o" "${san[@]}" -Wno-unused &&
           "$CC" "${san[@]}" $(printf "$work/san.d/%s.o\n" "${parts[@]}" | grep -v "/$part\.o$") "$d/$part.o" -lm -o "$d/test"; } 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(grep -m1 error "$d/err")"; status=1; continue; fi
    timeout 60 "$d/test" "$who" > "$d/log" 2>&1; rc=$?
    if [ "$rc" -ne 0 ] && grep "FAIL\|worker:\|ERROR\|runtime error" "$d/log" | grep -q "$want"; then echo "$name: ok control $n caught ($who: $want)"
    else echo "$name: FAIL control $n not caught as expected ($who: $want, exit $rc): $(grep 'FAIL\|worker:' "$d/log" | sort | uniq -c | head -3 | tr '\n' ';')"; status=1; fi
done
spu=('s/i & 1 ? 24 : 28/i \& 1 ? 28 : 24/' 's/spu_convts(in, 0)/spu_convts(v, 0)/' 's/e > 255 ? 0x7FFFFFFFu/e > 254 ? 0x7F7FFFFFu/')
for c in "${spu[@]}"; do
    n=$((n + 1)); d=$work/c$n; mkdir "$d"; cp "$lib"/*.[ch] "$d/"; sed -i "$c" "$d/ms_adpcm.c"
    if cmp -s "$d/ms_adpcm.c" "$lib/ms_adpcm.c" || ! both "$d" "$d/test"; then echo "$name: FAIL control $n of the two halves"; status=1
    elif timeout 60 "$d/test" > "$d/log" 2>&1; then echo "$name: FAIL control $n not caught (two halves)"; status=1
    else echo "$name: ok control $n caught (two halves)"; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS ($((${#controls[@]} + ${#workers[@]} + ${#spu[@]})) controls)" || echo "$name: FAIL"
exit "$status"
