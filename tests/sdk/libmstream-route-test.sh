#!/usr/bin/env bash
# libmstream batch 2 per-stream routing and envelope calls: build ms_route_api.c
# (and ms_env_api.c) with the core on
# the host compiler, run tests/sdk/libmstream-route-host.c, then run controls
# that each break one rule of ms_route_api.c and must make the test fail.
set -u
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
status=0
fail() { echo "libmstream-route: FAIL: $*"; status=1; }
ok() { echo "libmstream-route: ok   $*"; }
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
lib="$root/sdk/libmstream"
cc="${CC:-cc}"
command -v "$cc" > /dev/null 2>&1 || { echo "libmstream-route: no host C compiler: skipped"; exit 0; }

build() { # <ms_route_api.c> <output> [<ms_env_api.c>]
    "$cc" -std=c11 -O1 -g -Wall -Wextra -Werror -D_GNU_SOURCE -I"$lib" -I"$root/tests/sdk/libmstream-host-include" -idirafter "$root/sdk/include" \
        "$1" "$lib/ms_lock.c" "$lib/ms_core.c" "$lib/ms_dsp.c" "$lib/ms_render.c" "$lib/ms_fft.c" "${3:-$lib/ms_env_api.c}" "$lib/ms_priority_api.c" "$root/tests/sdk/libmstream-route-host.c" -lm -o "$2"
}

if build "$lib/ms_route_api.c" "$work/host" > "$work/build.log" 2>&1; then
    if timeout 60 "$work/host" > "$work/run.log" 2>&1; then
        ok "host: $(tail -1 "$work/run.log")"
    else
        cat "$work/run.log"
        fail "host test failed"
    fi
else
    cat "$work/build.log"
    fail "host build failed"
fi

controls=(
    's/if (st->route_dry\[i\] != 0.0f || st->route_wet\[i\] != 0.0f)/if (st->route_dry[i] != 0.0f)/'
    's/\tif (wet)\n\t\tst->route_wet\[i\] = gain;/\t(void)wet;/'
    's/static int routable(void) { return (ms_sys.config.flags \& MS_FLAG_ROUTABLE) != 0; }/static int routable(void) { return 1; }/'
    's/return i >= 0 \&\& i <= ms_sys.config.subs ? i : -1;/return i >= 0 \&\& i <= 31 ? i : -1;/'
    's/if (st->route_dry\[i\] != 0.0f || st->route_wet\[i\] != 0.0f)/if (st->route_wet[i] != 0.0f)/'
    's/\tif (!st || !routable())\n\t\treturn;/\tif (!st)\n\t\treturn;/'
    's/\tst->subbus = busNo;\n//'
    's/\treturn st->route_dry\[i\];/\treturn st->route_wet[i];/'
    's/ ^ ms_sys.time_buses >> (st->subbus \& MS_MAX_SUBS)) \& 1u/) \& 1u \&\& st/'
    's/	ms_set_error(CELL_MS_ERROR_BUSMISMATCH);\n	return 0;/	ms_set_error(CELL_MS_ERROR_BUSMISMATCH);\n	return 1;/'
    's/	if (!same_kind(st, i))\n		return -1;\n	st->subbus/	st->subbus/'
    's/	if (!same_kind(st, i))\n		return -1;\n	if (dry)/	if (dry)/'
    # env: prefix: the control mutates ms_env_api.c instead
    'env:s/env->Type > CELL_MS_ENVELOPE_EXP ||/0 ||/'
    'env:s/if (env->Point\[i\].X <= env->Point\[i - 1\].X) bad = 1;/(void)i;/'
    'env:s/(env->LoopStart != CELL_MS_ENVELOPE_NO_LOOP \&\& env->LoopStart >= n)/0/'
    'env:s/n < 1 || n > CELL_MS_ENVELOPE_MAX_POINTS/n < 1/'
    'env:s/env->Point\[i\].X \* (uint32_t)(MS_OUTPUT_RATE \/ 1000)/env->Point[i].X/'
    'env:s/if (st) st->env_bypass = Switch == CELL_MS_BYPASSED;/(void)st; (void)Switch;/'
)
n=0
for expr in "${controls[@]}"; do
    n=$((n + 1))
    target="$lib/ms_route_api.c"
    case $expr in env:*) target="$lib/ms_env_api.c"; expr=${expr#env:} ;; esac
    sed -z "$expr" "$target" > "$work/control$n.c"
    if cmp -s "$target" "$work/control$n.c"; then
        fail "control $n did not change the source (pattern no longer matches): $expr"
        continue
    fi
    # the test includes ms_core.h; the control copy needs the library directory on its include path
    if [ "$target" = "$lib/ms_env_api.c" ]; then
        build "$lib/ms_route_api.c" "$work/control$n" "$work/control$n.c" > "$work/control$n.log" 2>&1
    else
        build "$work/control$n.c" "$work/control$n" > "$work/control$n.log" 2>&1
    fi
    if [ $? -ne 0 ]; then
        fail "control $n does not build"
        continue
    fi
    timeout 20 "$work/control$n" > "$work/control$n.run" 2>&1
    rc=$?
    if [ $rc -eq 0 ]; then
        fail "control $n was NOT caught: $expr"
    elif [ $rc -eq 124 ]; then
        fail "control $n only timed out: $expr"
    else
        ok "control $n caught ($(grep -c '^FAIL' "$work/control$n.run") failing checks)"
    fi
done
[ $status -eq 0 ] && echo "libmstream-route: PASS" || echo "libmstream-route: FAIL"
exit $status
