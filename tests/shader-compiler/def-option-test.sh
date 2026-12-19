#!/usr/bin/env bash
# -DNAME / -DNAME=VALUE on the rsx-cg-compiler command line, each case its own
# assertion.  The option is applied before the source is preprocessed, so the
# value cases are made on the preprocessed text (--dump-preprocess) and on the
# exit status of the refusals; the branch-selection cases are made on a
# COMPILED container, because that is what the option is for.
#
# Value cases (on the preprocessed text):
#   -DNAME            the name is defined; its value is 1
#   -DNAME=VALUE      the name is defined to VALUE
#   -D NAME           the separated form (the C compilers accept it too)
#   the same name twice            the last value wins and a note is printed
#   -DNAME=            an empty value is accepted (the name expands to nothing)
#   -D1BAD, -DNAME-X   a name that is not a valid identifier is refused, exit 1
#   -D (as the last argument)   a bare -D is refused, exit 1
#
# Branch-selection cases (on a compiled container):
#   -D selects a branch of #ifdef / #if NAME == 3, and the container equals the
#   same source with the #define line written in; the define reaches a file
#   pulled in with #include; a #define NAME written in the source after -DNAME
#   wins (the preprocessor overwrites a macro silently, with no warning).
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
grep -qF "given more than once" "$work/err.txt" \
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
    grep -qF "invalid macro name" "$work/err.txt" \
        || fail "-D$bad must be refused with a message, stderr was: $(cat "$work/err.txt")"
    printf '  -D%-25s        -> refused, exit 1\n' "$bad"
done

# A bare -D as the LAST argument has nothing to consume: it is refused with the
# "needs a name" message and exit 1, the same message an empty -D specification
# gets.  (A -D that is NOT last consumes the next argument, which is the
# separated form; that is the case above.)  Run it with -D genuinely last, so
# the probe is not swallowed as its argument.
rc=0
set +e
"$compiler" --no-stdlib --dump-preprocess "$probe" -D >"$work/out.txt" 2>"$work/err.txt"
rc=$?
set -e
[[ $rc -eq 1 ]] || fail "a bare -D as the last argument must exit 1, got $rc (stderr: $(cat "$work/err.txt"))"
grep -qF -e "-D needs a name" "$work/err.txt" \
    || fail "a bare -D must print the 'needs a name' message, stderr was: $(cat "$work/err.txt")"
printf '  -D (last argument)          -> refused, exit 1\n'

# ---- branch selection on a COMPILED container -------------------------------
#
# A source that picks a branch on the macro.  -DNAME=3 must select the NAME==3
# branch, and the container must equal the same source with the #define line
# written in (the real use: -DVARIANT=3 compiles a variant).
branch="$work/branch.cg"
cat >"$branch" <<'CG'
#if defined(NAME)
#define HAS_NAME 1
#endif
#if NAME == 3
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(1,0,0,1); }
#else
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(0,1,0,1); }
#endif
CG

written="$work/written.cg"
cat >"$written" <<'CG'
#define NAME 3
#if defined(NAME)
#define HAS_NAME 1
#endif
#if NAME == 3
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(1,0,0,1); }
#else
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(0,1,0,1); }
#endif
CG

compile_to() {
    local out="$1"; shift
    local rc=0
    set +e
    "$compiler" --no-stdlib -p sce_fp_rsx --emit-container "$out" "$@" >"$work/c.err" 2>&1
    rc=$?
    set -e
    [[ $rc -eq 0 ]] || { cat "$work/c.err" >&2; fail "compile $* exited $rc"; }
    [[ -s "$out" ]] || fail "compile $* wrote no container"
}

compile_to "$work/d.vpo" -DNAME=3 "$branch"
compile_to "$work/w.vpo" "$written"
cmp -s "$work/d.vpo" "$work/w.vpo" \
    || fail "-DNAME=3 must select the same branch as a #define NAME line written in the source"
printf '  -DNAME=3 selects the #if NAME==3 branch; container == the written-in source\n'

# A different value selects the other branch, so the two containers differ.
compile_to "$work/d0.vpo" -DNAME=0 "$branch"
cmp -s "$work/d.vpo" "$work/d0.vpo" \
    && fail "-DNAME=0 must select a different branch than -DNAME=3, but the containers are equal"
printf '  -DNAME=0 selects the #else branch (container differs from -DNAME=3)\n'

# The define reaches a file pulled in with #include, and a -D on the command
# line selects the branch there.  inc.h carries the branch test (#if defined
# (NAME) && NAME == 3) with both branches; inc_main.cg includes it.  Compiling
# with -DNAME=3 must give the same container as the in-source -DNAME=3 case
# (d.vpo), and -D NAME=0 the same as d0.vpo.  A control proves the test is
# really watching the define: with a WRONG value in inc.h the -DNAME=3 case
# must NOT match d.vpo.
printf '#if defined(NAME) && NAME == 3\n#define SEL_RED 1\n#else\n#define SEL_RED 0\n#endif\n' >"$work/inc.h"
cat >"$work/inc_main.cg" <<'CG'
#include "inc.h"
#if SEL_RED
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(1,0,0,1); }
#else
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(0,1,0,1); }
#endif
CG
compile_to "$work/inc3.vpo" -I "$work" -DNAME=3 "$work/inc_main.cg"
compile_to "$work/inc0.vpo" -I "$work" -D NAME=0 "$work/inc_main.cg"
cmp -s "$work/inc3.vpo" "$work/d.vpo" \
    || fail "-DNAME=3 through #include must select the same branch as the in-source case (d.vpo)"
cmp -s "$work/inc0.vpo" "$work/d0.vpo" \
    || fail "-D NAME=0 through #include must select the same branch as the in-source case (d0.vpo)"
printf '  the define reaches a file pulled in with #include (inc3==d.vpo, inc0==d0.vpo)\n'

# Control: with a WRONG value hard-wired into inc.h, -DNAME=3 must NOT match
# d.vpo.  This is the check that the include case above is really watching the
# command-line define and not passing for an unrelated reason.
printf '#define NAME 3\n#if defined(NAME) && NAME == 3\n#define SEL_RED 1\n#else\n#define SEL_RED 0\n#endif\n' >"$work/inc.h"
compile_to "$work/incbad.vpo" -I "$work" -DNAME=0 "$work/inc_main.cg"
cmp -s "$work/incbad.vpo" "$work/d0.vpo" \
    && fail "control: a wrong value in inc.h must make -DNAME=0 select the other branch, but it matched d0.vpo"
printf '  control: a wrong value in inc.h changes the selected branch\n'

# A -D whose value is an expression: -D 'NAME=t.x==1' defines NAME to the
# text 't.x==1', so 'return NAME;' becomes 'return t.x == 1;'.  The first '='
# splits the name from the value, the rest is the value verbatim.
run_dump 0 "-D 'NAME=t.x==1'" "-D" "NAME=t.x==1"
grep -qF "return t.x == 1;" "$work/out.txt" \
    || fail "-D 'NAME=t.x==1' must expand NAME to 't.x == 1', got: $(cat "$work/out.txt")"
printf '  -D NAME=t.x==1             -> the value is the text after the first =\n'

# A #define NAME written in the source after -DNAME wins: the preprocessor
# overwrites a macro silently, with no warning, the same way a second #define of
# the same name in one source does.  -DNAME=3 then #define NAME 9 -> NAME==9.
cat >"$work/redef.cg" <<'CG'
#ifdef NAME
#define NAME 9
#endif
#if NAME == 9
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(0,0,1,1); }
#else
float4 main(float4 t : TEXCOORD0) : COLOR { return float4(1,1,0,1); }
#endif
CG
compile_to "$work/redef.vpo" -DNAME=3 "$work/redef.cg"
# The source #define wins, so the NAME==9 branch is taken; confirm on the dump.
set +e
"$compiler" --no-stdlib --dump-preprocess -DNAME=3 "$work/redef.cg" >"$work/r.out" 2>"$work/r.err"
rc=$?
set -e
[[ $rc -eq 0 ]] || fail "the #define-after--D source must preprocess, rc=$rc"
grep -qF "float4(0,0,1,1)" "$work/r.out" \
    || fail "a #define NAME written in the source must win over -DNAME=3, got: $(cat "$work/r.out")"
printf '  a #define NAME in the source wins over -DNAME (silent overwrite, no warning)\n'

printf 'def-option-test: PASS\n'
