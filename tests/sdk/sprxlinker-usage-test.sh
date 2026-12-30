#!/usr/bin/env bash
# sprxlinker's usage contract: an argument that begins with '-' is an option,
# not a path.  Without any file argument (and with --lp64 alone) it prints the
# usage on stderr and ends with 1, so a Makefile variable that expands to
# nothing (`sprxlinker $(ELF)`) fails the build instead of looking like
# success.  -h and --help print the usage on stdout and end with 0.  An
# unknown option is refused by name and no file is opened.  A path that
# begins with ./- is still a path.
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
sprxlinker="${1:-$repo_root/tools/sprx-linker/sprxlinker}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
[[ -x "$sprxlinker" ]] || fail "sprxlinker not executable: $sprxlinker"

work="$(mktemp -d "${TMPDIR:-/tmp}/sprxlinker-usage.XXXXXX")"
trap 'rm -rf "$work"' EXIT

# ---- (a) no argument: exit 1, stdout empty, stderr has "Usage:" ------------
rc=0
"$sprxlinker" > "$work/noarg.out" 2> "$work/noarg.err" || rc=$?
[[ "$rc" -eq 1 ]] || fail "(a) no argument: expected exit 1, got $rc"
[[ ! -s "$work/noarg.out" ]] || fail "(a) no argument: stdout must be empty, got $(head -1 "$work/noarg.out")"
grep -qF "Usage:" "$work/noarg.err" || fail "(a) no argument: stderr must have \"Usage:\", got $(head -1 "$work/noarg.err")"
printf '  ok: (a) no argument: exit 1, stdout empty, stderr has "Usage:"\n'

# ---- (b) only --lp64: the same --------------------------------------------
rc=0
"$sprxlinker" --lp64 > "$work/lp64.out" 2> "$work/lp64.err" || rc=$?
[[ "$rc" -eq 1 ]] || fail "(b) --lp64 only: expected exit 1, got $rc"
[[ ! -s "$work/lp64.out" ]] || fail "(b) --lp64 only: stdout must be empty, got $(head -1 "$work/lp64.out")"
grep -qF "Usage:" "$work/lp64.err" || fail "(b) --lp64 only: stderr must have \"Usage:\", got $(head -1 "$work/lp64.err")"
printf '  ok: (b) --lp64 only: exit 1, stdout empty, stderr has "Usage:"\n'

# ---- (c) -h and --help: exit 0, stdout has "Usage:", stderr empty ----------
for flag in -h --help; do
    rc=0
    "$sprxlinker" "$flag" > "$work/help.out" 2> "$work/help.err" || rc=$?
    [[ "$rc" -eq 0 ]] || fail "(c) $flag: expected exit 0, got $rc"
    grep -qF "Usage:" "$work/help.out" || fail "(c) $flag: stdout must have \"Usage:\", got $(head -1 "$work/help.out")"
    [[ ! -s "$work/help.err" ]] || fail "(c) $flag: stderr must be empty, got $(head -1 "$work/help.err")"
    printf '  ok: (c) %s: exit 0, stdout has "Usage:", stderr empty\n' "$flag"
done

# ---- (d) an unknown option: exit 1, stderr names it, no file opened ---------
rc=0
"$sprxlinker" --no-such-option > "$work/unknown.out" 2> "$work/unknown.err" || rc=$?
[[ "$rc" -eq 1 ]] || fail "(d) unknown option: expected exit 1, got $rc"
[[ ! -s "$work/unknown.out" ]] || fail "(d) unknown option: stdout must be empty, got $(head -1 "$work/unknown.out")"
grep -qF "unknown option: --no-such-option" "$work/unknown.err" \
    || fail "(d) unknown option: stderr must say \"unknown option: --no-such-option\", got $(head -1 "$work/unknown.err")"
! grep -qF "unable to open" "$work/unknown.err" \
    || fail "(d) unknown option: stderr must not say \"unable to open\", got $(head -1 "$work/unknown.err")"
printf '  ok: (d) unknown option: exit 1, stderr names it, no file opened\n'

# ---- (e) a path that begins with ./- is still a path ------------------------
rc=0
"$sprxlinker" "./-x" > "$work/dash.out" 2> "$work/dash.err" || rc=$?
[[ "$rc" -eq 1 ]] || fail "(e) ./-x: expected exit 1, got $rc"
grep -qF "unable to open elf file" "$work/dash.err" || fail "(e) ./-x: stderr must say \"unable to open elf file\", got $(head -1 "$work/dash.err")"
printf '  ok: (e) ./-x: exit 1, "unable to open elf file" — a path, not an option\n'

echo "sprxlinker-usage: PASS"
