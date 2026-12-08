#!/usr/bin/env bash
# snd3-audio-out-test.sh - the libsnd3 sample player core
# (samples/audio/common/snd3_audio_out_core.h) against scripted fake devices
# (tests/sdk/snd3-audio-out-host.c), then mutants of the core that must exit 1
# with the named check failing.
set -euo pipefail
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
src="$root/tests/sdk/snd3-audio-out-host.c"
hdr="$root/samples/audio/common/snd3_audio_out_core.h"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
command -v "$CC" >/dev/null 2>&1 || { echo "snd3-audio-out-test: SKIP (no host C compiler $CC)"; exit 0; }
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
build() { "$CC" -std=c11 -Wall -Wextra -Werror -O2 -I"$2" "$src" -o "$1"; }
build "$work/real" "$root/samples/audio/common"
rc=0; "$work/real" > "$work/real.log" 2>&1 || rc=$?
grep -v '^  audio:' "$work/real.log"
[[ $rc -eq 0 ]] || fail "real core: exit $rc"
[[ $(grep -c '^ok  ' "$work/real.log") -eq 46 ]] || fail "real core: expected 46 ok lines"
mutant() {
    local name=$1 check=$2 old=$3 new=$4 dir="$work/m-$1"
    mkdir -p "$dir"
    python3 - "$hdr" "$dir/snd3_audio_out_core.h" "$old" "$new" <<'PY'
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
mutant one-block-per-event 'backlog: the head moved 3' \
    'const uint64_t moved = (ri + o->n_block - o->last_ri) % o->n_block;' \
    'const uint64_t moved = (ri != o->last_ri) ? 1u : 0u;'
mutant destroy-attached-queue 'close step qdetach fails once' \
    'if (o->queue_made && !o->queue_set) {' 'if (o->queue_made) {'
mutant complete-on-written 'resync does not truncate' \
    'while (rc == 0 && o->rendered < want) {' 'while (rc == 0 && o->written < want + 1u) {'
mutant publish-without-relook 'slow render' \
    'if ((rc = snd3_ao_observe(o, 1)) != 0)
                return rc;' '(void)0;'
mutant close-hides-failure 'close step stop fails' \
    '    return o->first_err;
}

#endif' '    return 0;
}

#endif'
echo "snd3-audio-out-test: PASS"
