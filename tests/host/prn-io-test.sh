#!/usr/bin/env bash
# Build and run the prn_net bounded-socket host test, then five controls that
# must each fail by name.  Controls run in parallel.  The whole script takes
# about 45 seconds: a control without a time limit hangs until the watchdog.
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
[[ $(grep -c '^ok   ' "$TMP/real.log") -eq 12 ]] || { echo "real test: expected 12 ok lines" >&2; exit 1; }

# ---- controls ----
# Each control: copy prn_net.c to a temp dir, change it with sed, check that
# the file really changed, build, run, and require a failure with the expected
# case name.  Controls run in parallel.
# control NAME EXPR EXPECTED...: mutate prn_net.c with the sed expression EXPR,
# rebuild, and require that every EXPECTED case name fails.
control() {
    local name="$1"; local expr="$2"; shift 2
    local dir="$TMP/ctl-${name}"
    mkdir -p "$dir"
    cp "$root/tools/ps3dk-run/common/prn_net.c" "$dir/prn_net.c"
    sed -e "$expr" "$dir/prn_net.c" > "$dir/prn_net_mut.c"
    cmp -s "$dir/prn_net.c" "$dir/prn_net_mut.c" && { echo "control $name: the edit changed nothing" >&2; exit 1; }
    mv "$dir/prn_net_mut.c" "$dir/prn_net.c"
    "$CC" -O2 -Wall -Wextra \
          -I "$root/tests/host/prn-io-shim" \
          -I "$root/tools/ps3dk-run/common" \
          -include "$root/tests/host/prn-io-shim/lv2net.h" \
          "$root/tests/host/prn-io-test.c" \
          "$dir/prn_net.c" \
          "$root/tools/ps3dk-run/common/prn_hmac.c" \
          "$root/tools/ps3dk-run/common/prn_sha256.c" \
          -o "$dir/test" \
          -lpthread 2> "$dir/build.log" || { cat "$dir/build.log" >&2; echo "control $name: did not build" >&2; exit 1; }
    rc=0; "$dir/test" > "$dir/run.log" 2>&1 || rc=$?
    [[ $rc -ne 0 ]] || { cat "$dir/run.log"; echo "control $name: expected a failure, got exit 0" >&2; exit 1; }
    local caught=""
    local case_name
    for case_name in "$@"; do
        grep -q "^FAIL $case_name" "$dir/run.log" || { cat "$dir/run.log"; echo "control $name: '$case_name' did not fail" >&2; exit 1; }
        caught="${caught:+$caught, }$case_name"
    done
    echo "control $name: caught by '$caught'"
}

# Run all controls in parallel with per-PID exit-code collection.
pids=()
control no-rcvtimeo 's/if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &r, sizeof r) != 0) return -1;//' recv_timeout &
pids+=("$!")
control no-sndtimeo 's/if (setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &s, sizeof s) != 0) return -1;//' send_timeout &
pids+=("$!")
control short-send  's/ssize_t k = send(fd, c, n, 0);/ssize_t k = (n > 0) ? 1 : 0;/' send_timeout &
pids+=("$!")
control ignore-stop 's/if (prn_stop_check && wait_data(fd) != 0) return -1;/{}/' stop_check &
pids+=("$!")
control no-tag-diff 's/if (prn_tag_diff(tag, want)) return -1;//' chan_wrong_key chan_tamper &
pids+=("$!")
ctl_rc=0
for pid in "${pids[@]}"; do
    wait "$pid" || ctl_rc=1
done
[[ $ctl_rc -eq 0 ]] || exit 1

echo "prn-io-test: PASS"
