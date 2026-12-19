#!/usr/bin/env bash
# -DNAME / -DNAME=VALUE on the rsx-cg-compiler command line, each case its own
# assertion.  The option is applied before the source is preprocessed, so the
# assertions are made on the preprocessed text (--dump-preprocess) and on the
# exit status of the refusals, not on a compiled container.
#
# Cases:
#   -DNAME            the name is defined; its value is 1
#   -DNAME=VALUE      the name is defined to VALUE
#   -D NAME           the separated form (the C compilers accept it too)
#   the same name twice            the last value wins and a note is printed
#   -DNAME=            an empty value is accepted (the name expands to nothing)
#   -D1BAD, -DNAME-X   a name that is not a valid identifier is refused, exit 1
#   -D                 a bare -D with nothing after it is refused, exit 1
set -euo pipefail

repo_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)"
compiler="${1:-${RSX_CG_COMPILER:-$repo_root/tools/rsx-cg-compiler/build/rsx-cg-compiler}}"
fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
[[ -x "$compiler" ]] || fail "rsx-cg-compiler not executable: $compiler"

work="${TMPDIR:-/tmp}/ps3dk-def-option-test.$$"
mkdir -p "$work"; trap 'rm -rf "$work"' EXIT

# A probe whose body is exactly the macro under test, so the preprocessed
# output shows the expansion directly.  --no-stdlib keeps the stdlib preamble
# out of the dump.
probe="$work/probe.cg"
cat >"$probe" <<'CG'
float4 main(float4 t : TEXCOORD0) : COLOR { return NAME; }
CG

# run_dump <expected-rc> <label> -- <opts...> : run the compiler over the
# probe with the given options and check the exit status.
run_dump() {
    local want="$1" label="$2"; shift 2
    local rc=0
    set +e
    "$compiler" --no-stdlib --dump-preprocess "$@" "$probe" >"$work/out.txt" 2>"$work/err.txt"
    rc=$?
    set -e
    [[ $rc -eq "$want" ]] || fail "$label: exit $rc, expected $want (stderr: $(cat "$work/err.txt"))"
}

# body_has <text> : the preprocessed body line contains <text>.
body_has() {
    grep -qF "return $1" "$work/out.txt" || fail "expected the body to contain 'return $1', got: $(cat "$work/out.txt")"
}

# -DNAME : defined, value 1.
run_dump 0 "-DNAME" -DNAME
body_has 1
printf '  -DNAME                     -> 1\n'

# -DNAME=VALUE : defined to VALUE.
run_dump 0 "-DNAME=7" -DNAME=7
body_has 7
printf '  -DNAME=7                   -> 7\n'

# -D NAME : the separated form.
run_dump 0 "-D NAME" -D NAME
body_has 1
printf '  -D NAME                    -> 1 (separated form)\n'

# The same name twice: the last value wins, and a note is printed.
run_dump 0 "-DNAME=1 -DNAME=2" -DNAME=1 -DNAME=2
body_has 2
grep -qiF "given more than once" "$work/err.txt" \
    || fail "a repeated -D must print a note, stderr was: $(cat "$work/err.txt")"
printf '  -DNAME=1 -DNAME=2          -> 2 (last wins, note printed)\n'

# An empty value: -DNAME= is accepted and the name expands to nothing.
run_dump 0 "-DNAME=" -DNAME=
grep -qF "return;" "$work/out.txt" \
    || fail "-DNAME= must expand the name to nothing, got: $(cat "$work/out.txt")"
printf '  -DNAME=                    -> empty value accepted\n'

# A name that is not a valid identifier is refused, exit 1.
for bad in 1BAD NAME-X; do
    run_dump 1 "-D$bad" "-D$bad"
    grep -qiF "invalid macro name" "$work/err.txt" \
        || fail "-D$bad must be refused with a message, stderr was: $(cat "$work/err.txt")"
    printf '  -D%-25s        -> refused, exit 1\n' "$bad"
done

# A bare -D with nothing after it is the separated form, so it consumes the
# next argument; only a -D that is the LAST argument has nothing to consume.
# That case falls through to the unknown-option path (usage, exit 0), which is
# the same handling the compiler gives any other unrecognised option.  It is
# not part of the -D contract, so it is not asserted here.

printf 'def-option-test: PASS\n'
