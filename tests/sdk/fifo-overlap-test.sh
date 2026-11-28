#!/usr/bin/env bash
# Overlapped GCM FIFO wrap (sdk/libgcm_cmd/src/ps3tc_fifo_overlap.h): the CPU
# rewinds to begin without waiting for the RSX to drain, and must still never
# overwrite a word before the fetcher has read it.
#
# Builds the host model (fifo-overlap-test.c) against the real header, which
# must pass every scenario, then against six mutants of the header, each of
# which must FAIL (exit exactly 1), so the model is shown to see each defect:
#   ahead            the writable end is set past GET instead of behind it;
#   no-put           the lap test ignores PUT (GET <= PUT alone), so a lap the
#                    GPU has not started looks taken right after a wrap;
#   begin-put        PUT is published while current is still at begin,
#                    retracting the published old lap;
#   always-linear    every lap is treated as linear, so a CALL that keeps GET
#                    outside the ring lets the CPU overwrite unread words;
#   no-tail-release  a packet larger than the space below the tail waits for
#                    ever (the GPU idles at the tail, the CPU at begin);
#   new-lap-call     without the GET-outside-the-ring test and the cap below
#                    the old tail, a CALL in the new lap lets PUT equal the old
#                    tail and the JUMP stays pending for ever.
# The mutants run with a 128-word ring, where the large-packet case applies.
# Last, the real header is also built for a 4096-word ring.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
src="$repo_root/tests/sdk/fifo-overlap-test.c"
hdr="$repo_root/sdk/libgcm_cmd/src/ps3tc_fifo_overlap.h"
cc="${CC:-cc}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }

command -v "$cc" >/dev/null 2>&1 || fail "no host C compiler ($cc)"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

build() {  # build <dir with ps3tc_fifo_overlap.h> <exe> [extra cflags...]
    local inc=$1 exe=$2; shift 2
    "$cc" -std=c99 -O2 -Wall -Wextra -Werror -I"$inc" "$@" -o "$exe" "$src"
}

build "$(dirname "$hdr")" "$tmp/real"
"$tmp/real" || fail "real header failed the model"

mutant() {  # mutant <name> <old> <new> [<old2> <new2>]
    local name=$1 d="$tmp/m-$1"; shift
    mkdir -p "$d"
    python3 - "$hdr" "$d/ps3tc_fifo_overlap.h" "$@" <<'EOF'
import sys
src, dst, pairs = sys.argv[1], sys.argv[2], sys.argv[3:]
s = open(src).read()
for old, new in zip(pairs[0::2], pairs[1::2]):
    if s.count(old) != 1:
        sys.exit('mutant anchor not found exactly once: ' + old)
    s = s.replace(old, new)
open(dst, 'w').write(s)
EOF
    build "$d" "$d/model" -DWORDS=128u
    set +e; "$d/model" > "$d/out" 2>&1; rc=$?; set -e
    [ "$rc" -eq 1 ] || { cat "$d/out"; fail "mutant '$name' exited $rc, want 1 (the model did not see it)"; }
    echo "fifo-overlap-test: mutant $name correctly fails"
}

mutant ahead          'uint32_t lim = get - PS3TC_FIFO_OVERLAP_GUARD_BYTES;' 'uint32_t lim = get + 64u;'
mutant no-put         'if ((put != s->tail_off && get <= put)'            'if ((get <= put)'
mutant begin-put      'if (*cur != s->begin_off) {'                        'if (1) {'
mutant always-linear  'uint32_t off = begin;'                              'uint32_t off = begin; if (off < tail) { return 1; }'
mutant no-tail-release '} else if (*p->get == s->tail_off) {'              '} else if (0) {'
mutant new-lap-call   '|| get < s->begin_off || get > s->end_off) {' ') {'                       'if (lim > cap) lim = cap;' '(void)cap; if (lim > s->tail_off) { lim = s->tail_off; }'

for w in 128 4096; do
    build "$(dirname "$hdr")" "$tmp/real-$w" -DWORDS="${w}u"
    "$tmp/real-$w" > "$tmp/out-$w" || { cat "$tmp/out-$w"; fail "real header failed with a $w-word ring"; }
    echo "fifo-overlap-test: $w-word ring ok"
done
echo "fifo-overlap-test: PASS"
