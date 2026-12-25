#!/usr/bin/env bash
# Build and run the prn_net bounded-socket host test, then seven controls that
# must each fail by name.  Controls run in parallel.  The whole script takes
# about 20 seconds: a control without a time limit hangs until the watchdog,
# which is 10 seconds there and 30 in the real test.
set -euo pipefail

root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
CC=${CC:-cc}
command -v "$CC" >/dev/null 2>&1 || { echo "no C compiler in PATH ($CC)" >&2; exit 2; }

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# ---- build the real test ----
"$CC" -O2 -Wall -Wextra -Werror \
      -I "$root/tests/host/prn-io-shim" \
      -I "$root/tools/ps3dk-run/common" \
      -include "$root/tests/host/prn-io-shim/lv2net.h" \
      "$root/tests/host/prn-io-test.c" \
      "$root/tools/ps3dk-run/common/prn_net.c" \
      "$root/tools/ps3dk-run/common/prn_hmac.c" \
      "$root/tools/ps3dk-run/common/prn_sha256.c" \
      -o "$TMP/prn-io-test" \
      -lpthread

rc=0; "$TMP/prn-io-test" > "$TMP/real.log" 2>&1 || rc=$?
cat "$TMP/real.log"
[[ $rc -eq 0 ]] || { echo "real test: exit $rc" >&2; exit 1; }
[[ $(grep -c '^ok   ' "$TMP/real.log") -eq 13 ]] || { echo "real test: expected 13 ok lines" >&2; exit 1; }

# ---- controls ----
# control NAME EXPR EXIT "CASE: REASON"...: change a copy of prn_net.c with the
# sed expression EXPR, check that it really changed, build, and run only the
# named cases.  Each must fail for its reason (a regular expression for the
# start of the message), nothing else may fail, and the exit code must be EXIT.
control() {
    local name="$1"; local expr="$2"; local want="$3"; shift 3
    local dir="$TMP/ctl-${name}"
    mkdir -p "$dir"
    cp "$root/tools/ps3dk-run/common/prn_net.c" "$dir/prn_net.c"
    sed -e "$expr" "$dir/prn_net.c" > "$dir/prn_net_mut.c"
    cmp -s "$dir/prn_net.c" "$dir/prn_net_mut.c" && { echo "control $name: the edit changed nothing" >&2; exit 1; }
    mv "$dir/prn_net_mut.c" "$dir/prn_net.c"
    "$CC" -O2 -Wall -Wextra -DWATCHDOG_SECS=10 \
          -I "$root/tests/host/prn-io-shim" \
          -I "$root/tools/ps3dk-run/common" \
          -include "$root/tests/host/prn-io-shim/lv2net.h" \
          "$root/tests/host/prn-io-test.c" \
          "$dir/prn_net.c" \
          "$root/tools/ps3dk-run/common/prn_hmac.c" \
          "$root/tools/ps3dk-run/common/prn_sha256.c" \
          -o "$dir/test" \
          -lpthread 2> "$dir/build.log" || { cat "$dir/build.log" >&2; echo "control $name: did not build" >&2; exit 1; }
    local cases=() reason
    for reason in "$@"; do cases+=("${reason%%:*}"); done
    rc=0; "$dir/test" "${cases[@]}" > "$dir/run.log" 2>&1 || rc=$?
    [[ $rc -eq $want ]] || { cat "$dir/run.log"; echo "control $name: exit $rc, expected $want" >&2; exit 1; }
    [[ $(grep -c '^FAIL ' "$dir/run.log") -eq $# ]] || { cat "$dir/run.log"; echo "control $name: expected $# failures" >&2; exit 1; }
    for reason in "$@"; do
        grep -qE "^FAIL $reason" "$dir/run.log" || { cat "$dir/run.log"; echo "control $name: no '$reason'" >&2; exit 1; }
    done
    echo "control $name: caught by ${cases[*]}"
}

# Run all controls in parallel with per-PID exit-code collection.
pids=()
control no-rcvtimeo 's/if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &r, sizeof r) != 0) return -1;//' 99 "recv_timeout: hung" &
pids+=("$!")
control no-sndtimeo 's/if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &s, sizeof s) != 0) return -1;//' 99 "send_timeout: hung" &
pids+=("$!")
control short-write 's/ssize_t k = send(fd, c, n, 0);/& if (k > 0 \&\& (size_t)k < n) return -1;/' 1 "happy_path: round1 rc_tx=-1 " &
pids+=("$!")
control ignore-stop 's/if (prn_stop_check && wait_data(fd) != 0) return -1;/{}/' 99 "stop_check: hung" &
pids+=("$!")
control fixed-idle 's/idle >= prn_stop_idle_ms/idle >= 2000/' 1 "idle_bound: rc=-1 el=[12][.]" &
pids+=("$!")
control no-connect 's/^    return fd;/    return -1;/' 1 "connect_ok: fd=-1 " &
pids+=("$!")
control no-tag-diff 's/if (prn_tag_diff(tag, want)) return -1;//' 2 "chan_wrong_key: rc=0 " "chan_tamper: rc=0 " &
pids+=("$!")
ctl_rc=0
for pid in "${pids[@]}"; do
    wait "$pid" || ctl_rc=1
done
[[ $ctl_rc -eq 0 ]] || exit 1

echo "prn-io-test: PASS"
