#!/usr/bin/env bash
# hello-mstream-vag-test.sh - the music and the echo of samples/audio/hello-mstream-vag on the PC.
# The real spu/echo.c runs on the DMA mock, which delivers as late as the hardware may, against the
# definition of an echo.  Then the whole piece is mixed: never more voices than the program has, never
# near full scale, no jumps, and every plucked note at its end before the music ends.  The limit of the
# sample's own check is the number that the library's decoder gives for these sounds.  Mutants last.
#
# Needs vagconv, as `cargo build` makes it; VAGCONV names another.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
sample=$root/samples/audio/hello-mstream-vag
common=$root/samples/audio/common
mock=$root/tests/sdk/fixtures/spu-mfc-mock
CC=${CC:-cc}
PY=python3; command -v "$PY" > /dev/null 2>&1 || PY=python
VAGCONV=${VAGCONV:-$root/tools/target/debug/vagconv}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
command -v "$CC" > /dev/null 2>&1 || fail "no host C compiler ($CC)"
[[ -x "$VAGCONV" ]] || fail "no vagconv: $VAGCONV"

flags=(-std=gnu11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all
       -I"$common" -I"$mock")
sources=("$sample/spu/echo.c" "$sample/source/scene.c" "$common/vag.c" "$mock/mfc_mock.c" "$root/tests/sdk/hello-mstream-vag-host.c")
object() {  # SOURCE OBJECT
    local spu=()
    case $(basename "$1") in echo.c | hello-mstream-vag-host.c) spu=(-D__SPU__ -I"$root/sdk/include-spu") ;; esac
    "$CC" "${flags[@]}" -I"$sample/source" ${spu[@]+"${spu[@]}"} -c "$1" -o "$2"
}
mkdir "$work/o" "$work/vag"
for s in "${sources[@]}"; do object "$s" "$work/o/$(basename "$s" .c).o" || fail "build $(basename "$s")"; done
"$CC" "${flags[@]}" "$work"/o/*.o -lm -o "$work/host"
for s in pad pluck bass; do
    "$VAGCONV" build --out-dir "$work/vag" "$root/samples/audio/hello-spu-vag/assets/$s.vagproj" 2> "$work/log" || { cat "$work/log"; fail "vagconv build $s"; }
done
# The piece is mixed here with the numbers of main.c.
grep -q '^#define ECHO_LEVEL  *0\.5f' "$sample/source/main.c" || fail "ECHO_LEVEL of main.c is not the one of the host test"
grep -q '^#define ECHO_FEEDBACK  *0\.45f' "$sample/source/main.c" || fail "ECHO_FEEDBACK of main.c is not the one of the host test"

echoes() { "$1" echo 2>&1; }
scene() { "$1" scene "$work/vag/pad.vag" "$work/vag/pluck.vag" "$work/vag/bass.vag" 2>&1; }
echoes "$work/host" || fail "the echo"
scene "$work/host" || fail "the scene"


# The limit of the check, from the decoder of the library itself.
limit() {  # DIRECTORY-WITH-check.h
    "$CC" "${flags[@]}" -I"$1" -I"$root/sdk/libmstream" -I"$root/sdk/include" "$root/tests/sdk/hello-mstream-vag-limit.c" \
        "$root/sdk/libmstream/ms_adpcm.c" "$common/vag.c" -o "$work/limit" || return 1
    "$work/limit" "$work/vag/pad.vag" "$work/vag/pluck.vag" "$work/vag/bass.vag" 2>&1
}
limit "$sample/source" || fail "the limit of the check"

mutants=0
mutant() {  # NAME CHECK SOURCE OLD NEW WHAT-MUST-FAIL
    local dir=$work/m-$1 src out rc=0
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
    "$CC" "${flags[@]}" "$dir"/*.o -lm -o "$dir/host"
    out=$("$2" "$dir/host") || rc=$?
    [[ $rc -ne 0 && $out == *"$6"* ]] || fail "mutant $1 was not caught as '$6': ${out:0:300}"
    echo "mutant $1: caught, $(grep -m1 "$6" <<< "$out" | head -c 160)"
    mutants=$((mutants + 1))
}
nl=$'\n'
mutant line-not-waited   echoes echo.c "TAG, 0, 0);${nl}	wait_for_dma();${nl}${nl}	for" "TAG, 0, 0);${nl}${nl}	for" "effect: channel"
mutant put-not-waited    echoes echo.c "	wait_for_dma();                       /*" "	/*" "not waited for"
mutant place-not-kept    echoes echo.c "p->at[channel] = next;" "(void)next;" "effect: channel"
mutant one-line-for-both echoes echo.c "p->line + channel * ECHO_SAMPLES" "p->line + 0 * channel * ECHO_SAMPLES" "effect: channel"
mutant whole-block-late  echoes echo.c "(at + HALF) % ECHO_SAMPLES" "(at + BLOCK) % ECHO_SAMPLES" "effect: channel"
mutant no-feedback       echoes echo.c "p->feedback * w->old[i]" "0.0f * w->old[i]" "effect: channel"
mutant other-channels    echoes echo.c "out[i] = 0.0f" "out[i] = in[i]" "effect: channel"
mutant too-many-notes    scene scene.c "PAD_LIFE    (2u" "PAD_LIFE    (3u" "no voice is free"
mutant too-loud          scene scene.c "0.36f, k" "0.90f, k" "too near to full scale"
mutant pluck-after-end   scene scene.c "period >= SCENE_FADE" "period >= SCENE_FADE + SCENE_CHORD * 3u / 4u" "have not ended"
mutant pad-ends-early    scene scene.c "left / half" "0.0f" "gain jumps"
mutant bass-cut-off      scene scene.c "gain *= left / life * left / life;" "(void)left;" "gain jumps"
for other in 18 20; do  # neither smaller nor greater
    mkdir "$work/limit-$other"
    sed "s/^#define CHECK_MOST  19\$/#define CHECK_MOST  $other/" "$sample/source/check.h" > "$work/limit-$other/check.h"
    ! out=$(limit "$work/limit-$other") && [[ $out == *"CHECK_MOST $other"*"is not the greatest difference"* ]] || fail "a limit of $other was not caught: ${out:0:300}"
    echo "mutant limit-$other: caught"
    mutants=$((mutants + 1))
done
echo "hello-mstream-vag-test: PASS ($mutants mutants)"
