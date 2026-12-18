#!/usr/bin/env bash
# The stream record calls of libmstream (cellMSStreamSetInfo, GetInfo and the read calls) on the
# host, and its callbacks raised and delivered by two threads, with controls that must fail.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
name=libmstream-stream-test
lib=$root/sdk/libmstream
build() {   # build SOURCE_DIR OUTPUT
    "$CC" -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -I"$1" \
        -I"$root/tests/sdk/libmstream-host-include" -idirafter "$root/sdk/include" "$1/ms_api.c" "$1/ms_core.c" "$1/ms_dsp.c" \
        "$1/ms_render.c" "$1/ms_fft.c" "$root/tests/sdk/libmstream-stream-host.c" -lm -o "$2"
}
build "$lib" "$work/good" || { echo "$name: FAIL build"; exit 1; }
timeout 20 "$work/good" || { echo "$name: FAIL host test"; exit 1; }
threads() {   # threads SOURCE_DIR OUTPUT: the two-thread test with the thread sanitizer, then without it
    local flags="-std=gnu11 -O1 -g -Wall -Wextra -Werror -pthread -fno-pie -no-pie" src="$root/tests/sdk/libmstream-events-host.c"
    # shellcheck disable=SC2086
    "$CC" $flags -Wno-tsan -fsanitize=thread -I"$1" "$1/ms_core.c" "$1/ms_dsp.c" "$1/ms_render.c" "$1/ms_fft.c" "$src" -lm -o "$2-tsan" &&
        "$CC" $flags -I"$1" "$1/ms_core.c" "$1/ms_dsp.c" "$1/ms_render.c" "$1/ms_fft.c" "$src" -lm -o "$2-plain" || return 2
    timeout 60 "$2-tsan" > "$2.log" 2>&1 && timeout 60 "$2-plain" >> "$2.log" 2>&1
}
threads "$lib" "$work/threads" || { echo "$name: FAIL two threads"; head -40 "$work/threads.log"; exit 1; }
tail -1 "$work/threads.log"
status=0
# fields that are not read whole, and a copy that is used although it was written meanwhile
for c in 's/const int type = get(e->type), size = get(e->size);/const int type = e->type, size = e->size;/' 's/		if (get(e->seq) != seq) continue;//; s/(seq \& 1u) || //'; do
    d=$work/t${#c}; mkdir "$d"; cp "$lib"/*.[ch] "$d/"; sed -i "$c" "$d/ms_core.c"
    if cmp -s "$d/ms_core.c" "$lib/ms_core.c"; then echo "$name: FAIL a thread control changed nothing"; status=1; continue; fi
    threads "$d" "$d/test"; rc=$?
    if [ "$rc" -ne 0 ] && [ "$rc" -ne 2 ]; then echo "$name: ok thread control caught (exit $rc)"; else echo "$name: FAIL thread control not caught (exit $rc)"; status=1; fi
done
controls=(
    'ms_api.c s/	if (st->info_set) {.*//'
    'ms_api.c s/	st->info_set = 1;//'
    'ms_api.c s/ms_set_error(CELL_MS_ERROR_BADMODE); return -1;/return -1;/'
    'ms_api.c s/return st->status \& MS_ST_ON;/return 0;/'
    'ms_api.c s/(void \*)st->buf\[1\]/(void *)st->buf[0]/'
    'ms_api.c s/st->subbus \& ~CELL_MS_BUS_FLAG/st->subbus/'
    'ms_core.c s/st->pitch = MS_OUTPUT_RATE; st->channels = 1;//'
)
n=0
for c in "${controls[@]}"; do
    n=$((n + 1)); d=$work/c$n; mkdir "$d"; cp "$lib"/*.[ch] "$d/"
    sed -i "${c#* }" "$d/${c%% *}"
    if cmp -s "$d/${c%% *}" "$lib/${c%% *}"; then echo "$name: FAIL control $n changed nothing"; status=1; continue; fi
    if ! build "$d" "$d/test" 2> "$d/err"; then echo "$name: FAIL control $n did not build: $(head -c 300 "$d/err")"; status=1; continue; fi
    timeout 20 "$d/test" > "$d/log" 2>&1; rc=$?
    if [ "$rc" -eq 1 ]; then echo "$name: ok control $n caught"; else echo "$name: FAIL control $n not caught (exit $rc)"; status=1; fi
done
[ "$status" -eq 0 ] && echo "$name: PASS ($((${#controls[@]} + 2)) controls)" || echo "$name: FAIL"
exit "$status"
