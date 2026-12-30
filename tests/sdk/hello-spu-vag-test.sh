#!/usr/bin/env bash
# hello-spu-vag-test.sh - the mixer of samples/audio/hello-spu-vag on the PC.
# The real SPU source runs on the DMA mock and the real PPU control code runs
# against stand-ins for the PS3 calls (hello-spu-vag-host.c).  What comes out
# is compared by bytes with a model written from the definition
# (hello-spu-vag-model.py).  Then the scene, failures, and mutants that must
# be caught.
#
# Needs vagconv, as `cargo build` makes it; VAGCONV names another.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
sample="$root/samples/audio/hello-spu-vag"
common="$root/samples/audio/common"
fix="$root/tests/sdk/fixtures"
CC=${CC:-cc}
PY=python3; command -v "$PY" >/dev/null 2>&1 || PY=python
VAGCONV=${VAGCONV:-$root/tools/target/debug/vagconv}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
[[ -x "$VAGCONV" ]] || fail "no vagconv: $VAGCONV"

flags=(-std=c11 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined
       -fno-sanitize-recover=all -pthread -include "$fix/hello-spu-vag/host.h"
       -I"$sample/source" -I"$fix/hello-spu-vag" -I"$common" -I"$fix/spu-mfc-mock")
object() {  # SOURCE OBJECT
    local extra=()
    [[ $(basename "$1") != worker.c ]] || extra=(-Dmain=worker_main)
    [[ $(basename "$1") != main.c ]] || extra=(-Dmain=sample_main "-Dfree(p)=fake_free(p)" "-Dmemalign(a,n)=fake_memalign(a,n)")
    "$CC" "${flags[@]}" ${extra[@]+"${extra[@]}"} -c "$1" -o "$2"
}
sources=("$sample/spu/worker.c" "$sample/source/mix.c" "$sample/source/memory_source.c" "$sample/source/mixer.c"
         "$sample/source/scene.c" "$sample/source/check.c" "$sample/source/main.c" "$common/vag.c" "$fix/spu-mfc-mock/mfc_mock.c"
         "$root/tests/sdk/hello-spu-vag-host.c")
mkdir "$work/o"
for s in "${sources[@]}"; do object "$s" "$work/o/$(basename "$s" .c).o" || fail "build $(basename "$s")"; done
"$CC" "${flags[@]}" "$work"/o/*.o -o "$work/host"

# 1. The generator writes the committed bytes.
mkdir "$work/wav" "$work/vag" "$work/model"
"$PY" "$sample/assets/make-sounds.py" "$work/wav"
for s in pad pluck bass; do
    cmp "$work/wav/$s.wav" "$sample/assets/$s.wav" || fail "$s.wav is not what make-sounds.py writes"
    [[ $(git -C "$root" check-attr text -- "samples/audio/hello-spu-vag/assets/$s.wav") == *": unset" ]] \
        || fail "git may change the bytes of $s.wav (.gitattributes)"
    "$VAGCONV" build --out-dir "$work/vag" "$sample/assets/$s.vagproj" 2> "$work/$s.log" || { cat "$work/$s.log"; fail "vagconv build $s"; }
    "$VAGCONV" decode "$work/vag/$s.vag" "$work/vag/$s.wav" 2> /dev/null
done
echo "ok   generator bytes"

# 2. Against the model, on the PPU path and through the SPU program.
"$PY" "$root/tests/sdk/hello-spu-vag-model.py" "$work/model"
cases=(rates plain loops ends silent many loud low)
[[ $(find "$work/model" -name '*.txt' | wc -l) -eq ${#cases[@]} ]] || fail "the model has other cases"
values() {  # HOST WAY [lost]
    local c out
    for c in "${cases[@]}"; do
        out=$("$1" "$2" "$work/model/$c.txt" "$work/out.raw" ${3:-} 2>&1) || { echo "$c: ${out:0:300}"; return 1; }
        cmp "$work/out.raw" "$work/model/$c.raw" > "$work/cmp" 2>&1 || { echo "$c differs: $(head -1 "$work/cmp")"; return 1; }
    done
}
values "$work/host" ppu || fail "PPU against the model"
echo "ok   ${#cases[@]} cases, PPU equal to the model"
values "$work/host" spu || fail "SPU against the model"
echo "ok   ${#cases[@]} cases, SPU equal to the model"
values "$work/host" spu lost || fail "without events"
echo "ok   ${#cases[@]} cases with every event lost"
# The comparison sees one wrong bit.
"$work/host" spu "$work/model/many.txt" "$work/bit.raw" > /dev/null
"$PY" -c "import sys; p=sys.argv[1]; d=bytearray(open(p,'rb').read()); d[-4]^=1; open(p,'wb').write(d)" "$work/bit.raw"
if cmp -s "$work/bit.raw" "$work/model/many.raw"; then fail "a wrong bit was not seen"; fi

# 3. The checks of the sample, its scene, and failures.
checks() { (cd "$work/vag" && "$1" check pad.vag pluck.vag bass.vag pad.wav pluck.wav bass.wav 2>&1); }
want=$((13552 + 44100 + 35952))
out=$(checks "$work/host") || fail "check: ${out:0:300}"
[[ $out == "OK compared=$want" ]] || fail "check: $out"
echo "ok   the sample's checks, $want samples equal to vagconv decode"
(cd "$work/vag" && "$work/host" song pad.vag pluck.vag bass.vag) || fail "song"
for c in step dead last start join terminate; do
    out=$("$work/host" "$c" 2>&1) || fail "$c: ${out:0:300}"
    echo "ok   $c: $(tail -1 <<< "$out")"
done

# 4. main.c, whole.  The checks send orders 1 to 944: the three sounds up to
# 370, the times up to 568, then the scene.  The music follows.
end() { tail -c 300 <<< "$1"; }
sample() {  # HOST QUIT [DIR]
    "$1" sample "${3:-$work/vag}/hello-spu-vag.self" "$2" 2>&1
}
out=$(sample "$work/host" 0) || fail "main: $(end "$out")"
[[ $out == *"SPUVAG_OK compared=$want scene=375"*"rc=0 orders=4402 after-quit=0 port=1 played=3456" ]] || fail "main: $(end "$out")"
echo "ok   main.c: $(tail -1 <<< "$out")"
quits() {  # HOST: Quit in the middle of each check, then in the music and in its end
    local at out
    for at in 20 100 300 380 450 540 600 900; do
        out=$(sample "$1" "$at") || { echo "Quit at order $at: $(end "$out")"; return 1; }
        # Not one order more, no playback, and no word of a failure.
        [[ $out == *"SPUVAG_QUIT port closed"*"rc=0 orders=$at after-quit=0 port=0 played=0" ]] \
            || { echo "Quit at order $at: $(end "$out")"; return 1; }
        ! grep -Eiq 'differ|stop|answer|not |fail|playing' <<< "$out" || { echo "Quit at order $at says: $out"; return 1; }
    done
    for at in 947 2500 4300; do
        out=$(sample "$1" "$at") || { echo "Quit at order $at: $(end "$out")"; return 1; }
        [[ $out == *"SPUVAG_QUIT port closed"*"after-quit=6 port=1 "* ]] || { echo "Quit at order $at: $(end "$out")"; return 1; }
    done
}
quits "$work/host" || fail "Quit"
echo "ok   Quit in the middle of each check (8 places) and in the music (3 places)"
# A rate that makes some voice faster than MIX_MAX_STEP is refused before the
# first order, with and without the WAV files: 96000 Hz, which only a higher
# note makes too fast, and 3145728000 Hz, whose step is 0 in 32 bits.
rates() {  # HOST
    local name rate wav out
    for rate in 96000 3145728000; do
        for name in pad pluck bass; do
            for wav in with without; do
                changed "$name" "$rate" "$wav"
                out=$(sample "$1" 0 "$work/rate") || { echo "$name $rate $wav: $(end "$out")"; return 1; }
                [[ $out == *"$name.vag: "*"$rate Hz"*"SPUVAG_FAIL"*"rc=1 orders=0 "* ]] || { echo "$name $rate $wav: $(end "$out")"; return 1; }
            done
        done
    done
}
changed() {  # NAME RATE with|without: the sounds in $work/rate, one with another rate
    rm -rf "$work/rate"; mkdir "$work/rate"
    cp "$work"/vag/*.vag "$work/rate"
    [[ $3 == without ]] || cp "$work"/vag/*.wav "$work/rate"
    "$PY" -c "import sys; p=sys.argv[1]; d=bytearray(open(p,'rb').read()); d[16:20]=int(sys.argv[2]).to_bytes(4,'big'); open(p,'wb').write(d)" \
        "$work/rate/$1.vag" "$2"
}
rates "$work/host" || fail "a rate that is too high"
echo "ok   12 files with a rate that is too high are refused before the first order"
# Any other rate is allowed.
changed pluck 1 with
out=$(sample "$work/host" 0 "$work/rate") || fail "1 Hz: $(end "$out")"
[[ $out == *"SPUVAG_OK"*"rc=0 "* ]] || fail "1 Hz: $(end "$out")"
echo "ok   a rate of 1 Hz is played"
stops() { "$1" terminate 2>&1; }
steps() { "$1" step 2>&1; }
ends() { "$1" last 2>&1; }

# 5. Mutants.
mutants=0
mutant() {  # NAME CHECK SOURCE OLD NEW
    local dir="$work/m-$1" src
    mkdir "$dir"
    for src in "${sources[@]}"; do [[ $(basename "$src") != "$3" ]] || break; done
    "$PY" - "$src" "$dir/$3" "$4" "$5" <<'PY'
import sys
src, dst, old, new = sys.argv[1:5]
t = open(src, encoding='utf-8').read()
if t.count(old) != 1:
    sys.exit('mutant anchor not found exactly once: ' + old)
open(dst, 'w', encoding='utf-8', newline='\n').write(t.replace(old, new))
PY
    cp "$work"/o/*.o "$dir"
    object "$dir/$3" "$dir/$(basename "$3" .c).o" 2> "$dir/log" || { cat "$dir/log"; fail "mutant $1 did not build"; }
    "$CC" "${flags[@]}" "$dir"/*.o -o "$dir/host"
    local out rc=0
    out=$($2 "$dir/host" spu ${6:-}) || rc=$?
    [[ $rc -ne 0 ]] || fail "mutant $1 was not caught"
    echo "mutant $1: caught, $(tr '\n' ' ' <<< "$out" | head -c 160)"
    mutants=$((mutants + 1))
}
nl=$'\n'
# One wait for both: they may arrive in any order.
mutant answer-before-sound   values worker.c "sizeof(out), TAG_OUT, 0, 0);$nl        wait_all(1u << TAG_OUT);" "sizeof(out), TAG_ORDER, 0, 0);"
mutant event-before-answer   values worker.c "sizeof(answer), TAG_ORDER, 0, 0);$nl        wait_all(1u << TAG_ORDER);" "sizeof(answer), TAG_ORDER, 0, 0);"
mutant list-used-again       values worker.c "refills_done(wait_any(busy));" "{ (void)wait_any(0); busy &= ~1u; }"
mutant voice-restarts-early  values worker.c "    wait_for_half(s, 1);$nl" ""
mutant block-not-waited      values worker.c "    wait_for_half(s, s->playing);$nl" ""
mutant ends-with-transfers   values worker.c "refills_done(wait_all(busy));" "busy = 0;"
mutant loop-from-the-start   values worker.c "s->next = s->loop_start;" "s->next = 0;"
mutant clip-after-master     values mix.c "scale(clip16(l[i]), master)" "clip16(scale(l[i], master))"
mutant one-sample-late       values mix.c "(VAG_BLOCK_SAMPLES + 1u) << 16" "VAG_BLOCK_SAMPLES << 16"
mutant last-sample-cut       values mix.c "v->state == MIX_LAST && at > 0" "v->state == MIX_LAST"
mutant needs-every-event     values mixer.c "rc != 0 && rc != ETIMEDOUT" "rc != 0" lost
mutant slot-of-other-order   values mixer.c "return &MIXER_MEMORY->out[slot];" "return &MIXER_MEMORY->out[slot ^ 1u];"
mutant join-after-failure    stops  mixer.c "return first;              /* it was not ended: keep everything */" "(void)0;"
mutant quit-after-the-check  quits  check.c "if (check_stop && check_stop())" "if (0 && check_stop && check_stop())"
mutant quit-is-a-failure     quits  main.c "if (!why || why == check_stopped)" "if (!why)"
mutant rate-not-checked      rates  main.c "if (fast >= 0)" "if (fast >= 0 && 0)"
mutant step-in-32-bits       steps  mix.c "const uint64_t step" "const uint32_t step"
mutant last-orders-forgotten ends   mixer.c "spu.taken != spu.sent" "spu.taken > spu.sent"
echo "hello-spu-vag-test: PASS ($mutants mutants)"
