#!/usr/bin/env bash
# stub-hide-c-names.sh STUB.a LIBRARY.a... - makes every function that one of the libraries
# defines local in the stub archive, and prints the names.
#
# libc_stub.a imports from the firmware's own C library, which is not loaded when a program
# starts: a PS3 ends such a program before its first instruction (RPCS3 runs it).  A program
# that links -lc_stub, for spu_printf for example, must get fsync() or opendir() from the
# toolchain's C library, wherever -lc_stub stands on the link line.
set -euo pipefail
[ $# -ge 2 ] || { echo "usage: stub-hide-c-names.sh STUB.a LIBRARY.a..." >&2; exit 2; }
NM=${NM:-nm} OBJCOPY=${OBJCOPY:-objcopy}
for f in "$@"; do [ -s "$f" ] || { echo "stub-hide-c-names.sh: no $f" >&2; exit 1; }; done
stub=$1; shift
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
globals() { "$NM" --defined-only -g "$@" | awk 'NF == 3 && $3 !~ /^\./ { print $3 }' | LC_ALL=C sort -u; }
shared() { globals "$stub" > "$work/stub"; LC_ALL=C comm -12 "$work/stub" "$work/libraries"; }
globals "$@" > "$work/libraries"
[ -s "$work/libraries" ] || { echo "stub-hide-c-names.sh: the libraries define nothing" >&2; exit 1; }
shared > "$work/names"
[ -s "$work/names" ] || exit 0
"$OBJCOPY" --localize-symbols="$work/names" "$stub"
shared > "$work/left"   # on its own line: a failing nm stops the script
[ ! -s "$work/left" ] || { echo "stub-hide-c-names.sh: still visible in $stub: $(tr '\n' ' ' < "$work/left")" >&2; exit 1; }
cat "$work/names"
