#!/usr/bin/env bash
# run-queued-parallel.sh LIST EXPECTED [JOBS]
#
# Run every line of LIST (one shell-quoted command per line, written with
# printf %q) up to JOBS at a time (default: nproc), from the current
# directory.  Each command's output goes to its own log; after all finish,
# every log is printed in queue order, then each failing command is named.
#
# Exit 1 unless exactly EXPECTED commands were queued AND every one exited 0:
# a parallel run must not drop, skip or hide a command that the serial run
# would have executed.  Used by the CI step 'Automatic RSX initialization,
# wire and queue controls' for the independent auto-runtime-test.py runs
# (each writes only under its own --out directory).
#
#   run-queued-parallel.sh --self-test    check this runner's own contract
set -uo pipefail

self_test() {
    local d; d=$(mktemp -d); trap 'rm -rf "$d"' RETURN
    local me="${BASH_SOURCE[0]}" rc
    # all pass -> 0
    { printf '%q ' true; echo; printf '%q ' echo 'a b'; echo; } > "$d/ok"
    bash "$me" "$d/ok" 2 2 > "$d/ok.log" 2>&1; rc=$?
    [ $rc -eq 0 ] && grep -q '^queued-parallel: 2 run, 2 pass, 0 fail$' "$d/ok.log" && grep -q '^a b$' "$d/ok.log" \
        || { echo "self-test: all-pass case failed (rc=$rc)"; cat "$d/ok.log"; return 1; }
    # one fails -> 1, and the failing command is named
    { printf '%q ' true; echo; printf '%q ' sh -c 'echo boom; exit 3'; echo; } > "$d/bad"
    bash "$me" "$d/bad" 2 2 > "$d/bad.log" 2>&1; rc=$?
    [ $rc -eq 1 ] && grep -q '^FAIL (rc=3):' "$d/bad.log" && grep -q '^queued-parallel: 2 run, 1 pass, 1 fail$' "$d/bad.log" \
        || { echo "self-test: failing case not reported (rc=$rc)"; cat "$d/bad.log"; return 1; }
    # count mismatch -> 1 before running anything
    bash "$me" "$d/ok" 3 2 > "$d/cnt.log" 2>&1; rc=$?
    [ $rc -eq 1 ] && grep -q 'queued 2 command(s), expected 3' "$d/cnt.log" \
        || { echo "self-test: count mismatch not refused (rc=$rc)"; cat "$d/cnt.log"; return 1; }
    echo "run-queued-parallel: self-test PASS"
}

if [ "${1:-}" = "--self-test" ]; then self_test; exit $?; fi

list=${1:?usage: run-queued-parallel.sh LIST EXPECTED [JOBS]}
expect=${2:?usage: run-queued-parallel.sh LIST EXPECTED [JOBS]}
jobs=${3:-$(nproc)}
[ -f "$list" ] || { echo "queued-parallel: no list $list"; exit 1; }
n=$(wc -l < "$list")
if [ "$n" -ne "$expect" ]; then
    echo "queued-parallel: queued $n command(s), expected $expect"
    exit 1
fi
logs=$(mktemp -d)
trap 'rm -rf "$logs"' EXIT

# Each worker evaluates line I of the list; the status file is written last.
seq 1 "$n" | xargs -P "$jobs" -I{} bash -c '
    i=$1; cmd=$(sed -n "${i}p" "$2")
    eval "$cmd" > "$3/$i.log" 2>&1; echo $? > "$3/$i.rc"
' _ {} "$list" "$logs"

fail=0
for i in $(seq 1 "$n"); do
    echo "::group::[$i/$n] $(sed -n "${i}p" "$list")"
    cat "$logs/$i.log" 2>/dev/null
    echo "::endgroup::"
done
for i in $(seq 1 "$n"); do
    rc=$(cat "$logs/$i.rc" 2>/dev/null || echo missing)
    if [ "$rc" != 0 ]; then
        fail=$((fail + 1))
        echo "FAIL (rc=$rc): $(sed -n "${i}p" "$list")"
        tail -n 40 "$logs/$i.log" 2>/dev/null
    fi
done
echo "queued-parallel: $n run, $((n - fail)) pass, $fail fail"
[ "$fail" -eq 0 ]
