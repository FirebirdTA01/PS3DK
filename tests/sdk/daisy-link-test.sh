#!/usr/bin/env bash
# The SPU implementation is in headers. Existing link lines still request -ldaisy.
set -eu
if [ "${1:-}" = --ps3dev ]; then PS3DEV=$2; shift 2; fi
[ "$#" = 0 ] || { echo "usage: daisy-link-test.sh [--ps3dev DIR]" >&2; exit 2; }
[ -n "${PS3DEV:-}" ] || { echo "daisy-link: SKIP (set PS3DEV or --ps3dev)"; exit 0; }
cxx="$PS3DEV/spu/bin/spu-elf-g++"
sdk="${PS3DK:-$PS3DEV/ps3dk}/spu"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cat > "$work/main.cpp" <<'CPP'
#include <cell/daisy.h>
#ifdef NEED_SYMBOL
extern "C" int daisy_missing_operation();
int main() { return daisy_missing_operation(); }
#else
int main() { return 0; }
#endif
CPP
link() {
    "$cxx" -O2 -I"$sdk/include" "$@" "$work/main.cpp" -ldaisy -o "$work/main.elf"
}
link
cmp "$PS3DEV/spu/spu-elf/lib/libdaisy.a" "$sdk/lib/libdaisy.a"
if link -DNEED_SYMBOL 2>"$work/err"; then
    echo "daisy-link: undefined operation accepted" >&2
    exit 1
fi
grep -q 'undefined reference.*daisy_missing_operation' "$work/err" || { cat "$work/err" >&2; exit 1; }
echo "PASS: daisy-link-test"
