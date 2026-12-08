#!/usr/bin/env bash
# voice-loop-test.sh - the hello-ppu-voice lifecycle and stream core
# (samples/audio/hello-ppu-voice/source/voice_loop_core.h) against the
# scripted fake device (tests/sdk/voice-loop-host.c), then mutants of the core
# that must exit 1 with the named check failing.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/voice-loop-host.c"
hdr="$root/samples/audio/hello-ppu-voice/source/voice_loop_core.h"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || { echo "voice-loop-test: SKIP (no host C compiler $CC)"; exit 0; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
build() { "$CC" -std=c11 -Wall -Wextra -Werror -O2 -I"$2" "$src" -o "$1"; }
build "$work/real" "$(dirname "$hdr")"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
cat "$work/real.log"
[[ $rc -eq 0 ]] || fail "real core: exit $rc"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 26 ]] || fail "real core: expected 26 ok lines"
mutant() {
    local name=$1 check=$2 old=$3 new=$4 dir="$work/m-$1"
    mkdir -p "$dir"
    python3 - "$hdr" "$dir/voice_loop_core.h" "$old" "$new" <<'PY'
import sys
src, dst, old, new = sys.argv[1:5]
t = open(src, encoding='utf-8').read()
if t.count(old) != 1:
    sys.exit('mutant anchor not found exactly once: ' + old)
open(dst, 'w', encoding='utf-8').write(t.replace(old, new))
PY
    build "$dir/model" "$dir" 2> "$dir/build.log" || { cat "$dir/build.log" >&2; fail "mutant $name: did not build"; }
    local rc=0; "$dir/model" > "$dir/model.log" 2>&1 || rc=$?
    [[ $rc -eq 1 ]] || { cat "$dir/model.log"; fail "mutant $name: expected exit 1, got $rc"; }
    grep -q "^FAIL $check" "$dir/model.log" || { cat "$dir/model.log"; fail "mutant $name: '$check' did not fail"; }
    echo "mutant $name: caught by '$check' (exit 1)"
}
mutant release-after-failed-end 'close fails at end' \
    '    if (!g->inited) {
        if (g->container) {' '    {
        if (g->container) {'
mutant release-after-failed-stop 'close fails at stop' \
    '            return g->first_err;        /* the engine may still run: keep everything */' \
    '            (void)0;'
mutant trust-byte-counts 'odd read size fails' \
    'return got <= asked && (got % (uint32_t)sizeof(int16_t)) == 0u;' 'return (void)got, (void)asked, 1;'
mutant judge-on-read 'late signal: too little emitted' \
    'return s->err == 0 && s->played_loud >= s->source_frames / 2u' \
    'return s->err == 0 && s->read >= s->source_frames / 2u'
echo "voice-loop-test: PASS"
