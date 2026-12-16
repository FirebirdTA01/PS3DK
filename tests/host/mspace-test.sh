#!/usr/bin/env bash
# runtime/lv2/librt/mspace.c against a model, with 64-bit and, where the
# compiler can, 32-bit words; and two broken copies that the test must find.
set -eu
root=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd -P)
cc=${CC:-cc}
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT
mkdir "$work/inc" "$work/bad"
# Only this header: sdk/include has PS3 versions of libc's.
cp "$root/sdk/include/mspace.h" "$work/inc/"
flags="-std=gnu11 -O2 -Wall -Wextra -Werror -I$work/inc"
build() { "$cc" $flags "$@" "$root/tests/host/mspace-test.c" -o "$work/t"; }

build -fsanitize=undefined -fno-sanitize-recover -I"$root/runtime/lv2/librt"; "$work/t"
if echo 'int main(void){return 0;}' > "$work/e.c" && "$cc" -m32 "$work/e.c" -o "$work/e" 2>/dev/null; then
    build -m32 -I"$root/runtime/lv2/librt"; "$work/t"
else
    echo "mspace-test: no 32-bit host libraries, 64-bit only"
fi

mutant() {
    sed "$1" "$root/runtime/lv2/librt/mspace.c" > "$work/bad/mspace.c"
    cmp -s "$work/bad/mspace.c" "$root/runtime/lv2/librt/mspace.c" && { echo "mspace-test: FAIL: the change did not apply: $1"; exit 1; }
    build -I"$work/bad"
    if "$work/t" > "$work/out" 2>&1; then echo "mspace-test: FAIL: not found: $1"; exit 1; fi
}
mutant 's/after(c)->size &= ~PREV_USED;//'
mutant 's/size = ROUND(size + WORD);/size = ROUND(size);/'
echo "mspace-test: both broken copies found"
