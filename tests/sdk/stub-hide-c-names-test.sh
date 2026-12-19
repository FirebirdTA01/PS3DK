#!/usr/bin/env bash
# A program that links a firmware import stub before the C library gets the C library's
# functions (scripts/stub-hide-c-names.sh).  Built with the host compiler.
set -u
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
name=stub-hide-c-names-test
CC=${CC:-cc}
work=$(mktemp -d) || exit 1
trap 'rm -rf "$work"' EXIT
cd "$work" || exit 1
fail() { echo "$name: FAIL $*"; exit 1; }
echo 'int same(void) { return 1; } int import_only(void) { return 10; }' > stub.c
echo 'int same(void) { return 2; } int library_only(void) { return 20; }' > library.c
echo 'int other(void) { return 3; }' > other.c
echo 'int same(void), import_only(void), library_only(void); int main(void) { return same() + import_only() + library_only(); }' > main.c
for f in stub library other main; do "$CC" -c -ffunction-sections "$f.c" -o "$f.o" || fail "build $f"; done
ar rcs stub.a stub.o; ar rcs library.a library.o; ar rcs other.a other.o; cp stub.a before.a
# the fault: the stub is first and both are needed, so its function is taken or the names clash
"$CC" main.o before.a library.a -o bad 2> clash && { ./bad; [ $? -eq 32 ] && fail "the fault does not show without the script"; }
out=$(bash "$root/scripts/stub-hide-c-names.sh" stub.a other.a library.a) || fail "the script"
[ "$out" = same ] || fail "names: '$out'"
"$CC" main.o stub.a library.a -o good || fail "link"
./good; [ $? -eq 32 ] || fail "the stub's function was used"
out=$(bash "$root/scripts/stub-hide-c-names.sh" stub.a library.a) && [ -z "$out" ] || fail "second run: '$out'"
bash "$root/scripts/stub-hide-c-names.sh" stub.a missing.a 2> /dev/null && fail "a missing library is accepted"
cp before.a stub.a
OBJCOPY=true bash "$root/scripts/stub-hide-c-names.sh" stub.a library.a > /dev/null 2>&1 && fail "a name that stays visible is accepted"
# an nm that fails after the change is not taken for "nothing left"
printf '#!/bin/sh\ntouch "%s/changed"\n' "$work" > fake-objcopy
printf '#!/bin/sh\n[ -e "%s/changed" ] && exit 1\nexec nm "$@"\n' "$work" > fake-nm
chmod +x fake-objcopy fake-nm
OBJCOPY=$work/fake-objcopy NM=$work/fake-nm bash "$root/scripts/stub-hide-c-names.sh" stub.a library.a > /dev/null 2>&1 && fail "a failing nm is accepted"
[ -e changed ] || fail "the failing nm was not reached"
# the build uses it for both data models, with the library that has the file functions
grep -q 'stub-hide-c-names.sh' "$root/scripts/build-cell-stub-archives.sh" || fail "the stub build does not use the script"
grep -q 'libsysbase.a' "$root/scripts/build-cell-stub-archives.sh" || fail "the stub build leaves out libsysbase.a"
echo "$name: PASS"
