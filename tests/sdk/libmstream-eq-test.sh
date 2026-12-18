#!/usr/bin/env bash
# The equaliser curves of libmstream: build ms_eq_api.c with the host compiler, run
# tests/sdk/libmstream-eq-host.c, then run controls that each break one rule
# and must make the test fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
src="$root/sdk/libmstream/ms_eq_api.c"
cc="${CC:-cc}"
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
status=0
fail() { echo "libmstream-eq: FAIL: $*"; status=1; }
command -v "$cc" > /dev/null 2>&1 || { echo "libmstream-eq: FAIL: no host C compiler ($cc)"; exit 1; }

build() { # <ms_eq_api.c> <output>
    "$cc" -std=c11 -O1 -g -Wall -Wextra -Werror -I"$root/sdk/libmstream" -I"$root/tests/sdk/libmstream-host-include" \
        -idirafter "$root/sdk/include" "$1" "$root/tests/sdk/libmstream-eq-host.c" -lm -o "$2"
}

build "$src" "$work/host" || { echo "libmstream-eq: FAIL: build"; exit 1; }
timeout 60 "$work/host" || fail "host test"

controls=(
    's/hz <= MAX_HZ ?/hz < MAX_HZ ?/'
    's/(unsigned)index >= s->nPoints/(unsigned)index > s->nPoints/'
    's/\tplace(s->xy, (int)s->nPoints, i);//'
    's/p->y = y > 0.0f ? y : 0.0f;/p->y = y;/'
    's/\tfor (unsigned i = 1; i < s->nPoints; i++) place(s->xy, (int)i + 1, (int)i);\n//'
    's/float nx = offset ? p->x + x : x/float nx = x/'
    's/(float)(i + 1) \* BAND_HZ/(float)i * BAND_HZ/'
    's/(int)ceilf(b->x \/ BAND_HZ)/to/'
    's/b->y >= a->y ? t \* t \* t : 1.0f - (1.0f - t) \* (1.0f - t) \* (1.0f - t)/t * t * t/'
    's/0.5f - 0.5f \* cosf(3.14159265f \* t)/t/'
    's/if (mode > CELL_MS_EQ_CUBIC) return fail(CELL_MS_ERROR_INVAL);//'
    's/if (from < 0 || to < 0) return fail(CELL_MS_ERROR_OUTOFRANGE);/if (from < 0 || to < 0) continue;/'
    's/if (!(pos >= 0.0f \&\& pos <= 1.0f))/if (pos < 0.0f || pos > 1.0f)/'
    's/\* pos;/* (1.0f - pos);/'
)
n=0
for expr in "${controls[@]}"; do
    n=$((n + 1))
    sed -z "$expr" "$src" > "$work/c$n.c"
    cmp -s "$src" "$work/c$n.c" && { fail "control $n does not change the source: $expr"; continue; }
    build "$work/c$n.c" "$work/c$n" > "$work/c$n.log" 2>&1 || { fail "control $n does not build"; tail -3 "$work/c$n.log"; continue; }
    timeout 20 "$work/c$n" > "$work/c$n.run" 2>&1
    rc=$?
    if [ $rc -eq 0 ]; then fail "control $n was not caught: $expr"
    elif [ $rc -eq 124 ]; then fail "control $n only timed out: $expr"
    else echo "libmstream-eq: ok control $n caught (exit $rc, $(grep -c '^FAIL' "$work/c$n.run") failing checks)"; fi
done
[ $status -eq 0 ] && echo "libmstream-eq: PASS ($n controls)" || echo "libmstream-eq: FAIL"
exit $status
