#!/usr/bin/env bash
# hello-ppu-vag-test.sh - the sound and the decoder of samples/audio/hello-ppu-vag
# on the PC: the generator gives the committed WAV, the decoder agrees with
# vagconv by value (one pass) and with its player (through the loop), damaged
# files are refused without a read outside the buffer, and the loop has no
# click.  Then mutants of the decoder that must be caught.
#
# Needs vagconv and its example vag-play-blocks, as `cargo build --all-targets`
# makes them; VAGCONV and VAG_PLAY_BLOCKS name others.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
sample="$root/samples/audio/hello-ppu-vag"
common="$root/samples/audio/common"
CC=${CC:-cc}
PY=python3; command -v "$PY" >/dev/null 2>&1 || PY=python
data="$root/tests/sdk/hello-ppu-vag-data.py"
VAGCONV=${VAGCONV:-$root/tools/target/debug/vagconv}
VAG_PLAY_BLOCKS=${VAG_PLAY_BLOCKS:-$root/tools/target/debug/examples/vag-play-blocks}
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT

# 1. The generator writes the committed bytes.
[[ -f "$sample/assets/make-tune.py" ]] || fail "no generator: $sample/assets/make-tune.py"
"$PY" "$sample/assets/make-tune.py" "$work/tune.wav"
cmp "$work/tune.wav" "$sample/assets/tune.wav" || fail "tune.wav is not what make-tune.py writes"
[[ $(git -C "$root" check-attr text -- samples/audio/hello-ppu-vag/assets/tune.wav) == *": unset" ]] \
    || fail "git may change the bytes of tune.wav (.gitattributes)"
echo "ok   generator bytes"

command -v "$CC" >/dev/null 2>&1 || fail "no host C compiler ($CC)"
[[ -x "$VAGCONV" ]] || fail "no vagconv: $VAGCONV"
[[ -x "$VAG_PLAY_BLOCKS" ]] || fail "no vag-play-blocks: $VAG_PLAY_BLOCKS"
build() {  # OUT DIR-WITH-vag.c
    "$CC" -std=c11 -Wall -Wextra -Werror -g -O1 -fsanitize=address,undefined -fno-sanitize-recover=all \
        -I"$2" -I"$sample/source" -I"$common" "$root/tests/sdk/hello-ppu-vag-host.c" "$2/vag.c" "$sample/source/check.c" -o "$1"
}
build "$work/host" "$common"
for p in once loop; do
    "$VAGCONV" build --out-dir "$work" "$sample/assets/tune-$p.vagproj" 2> "$work/$p.log" || { cat "$work/$p.log"; fail "vagconv build tune-$p"; }
    "$VAGCONV" decode "$work/tune-$p.vag" "$work/tune-$p.wav" 2> /dev/null
done

# 2. By value.  BLOCKS goes through the loop of tune-loop three times.
info=$("$work/host" dump "$work/tune-loop.vag" 0 "$work/none.raw")
count=$(sed -n 's/.*blocks=\([0-9]*\).*/\1/p' <<< "$info")
first=$(sed -n 's/.*loop_start=\([0-9]*\).*/\1/p' <<< "$info")
[[ -n "$count" && -n "$first" && $first -gt 0 ]] || fail "tune-loop.vag has no loop behind its start: $info"
blocks=$((count + 3 * (count - first)))
values() {  # HOST: the comparisons a wrong decoder must not pass
    local out p
    for p in once loop; do
        out=$("$1" check "$work/tune-$p.vag" "$work/tune-$p.wav") || { echo "tune-$p first pass: $out"; return 1; }
        [[ $out == "OK compared=$((count * 28))" ]] || { echo "tune-$p first pass: $out"; return 1; }
        "$1" dump "$work/tune-$p.vag" "$blocks" "$work/c.raw" > /dev/null || return 1
        "$VAG_PLAY_BLOCKS" "$work/tune-$p.vag" "$blocks" "$work/r.raw"
        cmp "$work/c.raw" "$work/r.raw" > /dev/null || { echo "tune-$p through the loop: differs"; return 1; }
        [[ $p != loop || $(wc -c < "$work/c.raw") -eq $((blocks * 56)) ]] || { echo "tune-loop: too short"; return 1; }
    done
}
values "$work/host" || fail "values"
echo "ok   by value: $((count * 28)) samples of one pass, $((blocks * 28)) samples through the loop"

# The comparison itself must see one wrong sample, and a reference that is no WAV or too short.
"$PY" - "$work" <<'PY'
import sys
from pathlib import Path
d = Path(sys.argv[1]); w = bytearray((d / 'tune-loop.wav').read_bytes())
(d / 'short.wav').write_bytes(w[:-2]); (d / 'head.wav').write_bytes(w[:20]); (d / 'text.wav').write_bytes(b'no wav' * 20)
w[-2] ^= 1; (d / 'last.wav').write_bytes(w)
PY
for ref in last short head text; do
    rc=0; out=$("$work/host" check "$work/tune-loop.vag" "$work/$ref.wav") || rc=$?
    [[ $rc -eq 1 && $out != OK* ]] || fail "reference $ref.wav: exit $rc, $out"
done
echo "ok   wrong references are refused"

# 3. Damaged files.
mkdir "$work/bad"
"$PY" "$data" damage "$work/tune-loop.vag" "$work/bad" | tr -d '\r' > "$work/bad.txt"
refused() {  # HOST
    local name why rc out
    while IFS=$'\t' read -r name why; do
        rc=0; out=$("$1" dump "$work/bad/$name.vag" "$blocks" "$work/bad.raw" 2>&1) || rc=$?
        [[ $rc -eq 1 && $out == FAIL*"$why"* ]] || { echo "$name: exit $rc, ${out:0:300}"; return 1; }
    done < "$work/bad.txt"
}
refused "$work/host" || fail "damaged files"
[[ $(wc -l < "$work/bad.txt") -eq 16 ]] || fail "expected 16 damaged files"
echo "ok   16 damaged files are refused (ASan, UBSan)"

# 4. The join, against the tune written out without a loop.
"$PY" "$sample/assets/make-tune.py" --passes 4 "$work/ideal.wav"
"$work/host" dump "$work/tune-loop.vag" "$blocks" "$work/played.raw" > /dev/null
"$PY" "$data" join "$work/played.raw" "$work/ideal.wav" $((first * 28)) $((count * 28)) "loop" || fail "the loop clicks"
# Control: the same tune with a loop that starts 100 blocks late.
bad=$((first + 100))
printf '{"project":"vag","version":1,"input":"tune.wav","output":"bad.vag","loop":{"start":%d,"end":%d}}' \
    $((bad * 28)) $((count * 28)) > "$work/bad.vagproj"
"$VAGCONV" build "$work/bad.vagproj" 2> /dev/null
"$work/host" dump "$work/bad.vag" "$blocks" "$work/bad-played.raw" > /dev/null
rc=0; "$PY" "$data" join "$work/bad-played.raw" "$work/ideal.wav" $((bad * 28)) $((count * 28)) "wrong control" || rc=$?
[[ $rc -eq 1 ]] || fail "the wrong loop was not noticed (exit $rc)"

# 5. Mutants of the decoder.
mutant() {  # NAME CHECK OLD NEW
    local dir="$work/m-$1"
    mkdir "$dir"
    "$PY" - "$common/vag.c" "$dir/vag.c" "$3" "$4" <<'PY'
import sys
src, dst, old, new = sys.argv[1:5]
t = open(src, encoding='utf-8').read()
if t.count(old) != 1:
    sys.exit('mutant anchor not found exactly once: ' + old)
open(dst, 'w', encoding='utf-8', newline='\n').write(t.replace(old, new))
PY
    build "$dir/host" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log"; fail "mutant $1 did not build"; }
    local out rc=0
    out=$("$2" "$dir/host") || rc=$?
    [[ $rc -ne 0 ]] || fail "mutant $1 was not caught"
    echo "mutant $1: caught, $(head -c 160 <<< "$out" | head -1)"
}
mutant wrong-filter values '{ 115, -52 }' '{ 115, -53 }'
mutant history-cleared-at-jump values 's->next = s->loop_start;' 's->next = s->loop_start, s->hist[0] = s->hist[1] = 0;'
mutant size-not-checked refused 'field > size - VAG_HEADER_BYTES' 'field > UINT32_MAX - 15u'
mutant filter-not-checked refused '(b[0] >> 4) > 4u' '(b[0] >> 4) > 15u'
echo "hello-ppu-vag-test: PASS"
